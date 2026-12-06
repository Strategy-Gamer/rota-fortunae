#include "human.h"

#include "core/hash.h"
#include "core/noise.h"
#include "core/parallel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numeric>
#include <queue>
#include <unordered_map>

namespace rota::physical {

using noise::lerp;
using noise::saturate;
using noise::smoothstep;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr float PI = 3.14159265f;
constexpr int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
constexpr float DD8[8] = { 1.f, 1.4142f, 1.f, 1.4142f, 1.f, 1.4142f, 1.f, 1.4142f };
constexpr float SHORE_PULL = 0.6f; // rank added per metre a plot lies further from the sea than the town centre
constexpr float SHORE_BAND = 0.5f; // the toll stops this far inland, as a share of the layout radius

// Metres from each cell to the nearest cell of the given kind (two-pass chamfer distance).
void distance_to(const Grid<std::uint8_t>& kind, std::uint8_t target, float spacing, Grid<float>& out) {
    out.resize(kind.w, kind.h, 1e30f);
    for (std::size_t i = 0; i < kind.size(); ++i)
        if (kind[i] == target) out[i] = 0.f;
    const float d1 = spacing, d2 = spacing * 1.41421356f;
    for (int y = 0; y < kind.h; ++y) {
        for (int x = 0; x < kind.w; ++x) {
            float& v = out.at(x, y);
            if (x > 0) v = std::min(v, out.at(x - 1, y) + d1);
            if (y > 0) {
                v = std::min(v, out.at(x, y - 1) + d1);
                if (x > 0) v = std::min(v, out.at(x - 1, y - 1) + d2);
                if (x + 1 < kind.w) v = std::min(v, out.at(x + 1, y - 1) + d2);
            }
        }
    }
    for (int y = kind.h - 1; y >= 0; --y) {
        for (int x = kind.w - 1; x >= 0; --x) {
            float& v = out.at(x, y);
            if (x + 1 < kind.w) v = std::min(v, out.at(x + 1, y) + d1);
            if (y + 1 < kind.h) {
                v = std::min(v, out.at(x, y + 1) + d1);
                if (x + 1 < kind.w) v = std::min(v, out.at(x + 1, y + 1) + d2);
                if (x > 0) v = std::min(v, out.at(x - 1, y + 1) + d2);
            }
        }
    }
}

// Multi-source Dijkstra over a per-cell cost. Sources carry a starting cost and a label.
void dijkstra(const Grid<float>& cost, const std::vector<std::pair<int, float>>& sources,
    const std::vector<int>& labels, Grid<float>& dist, Grid<std::int32_t>* label_out) {
    const int w = cost.w;
    dist.resize(cost.w, cost.h, 1e30f);
    if (label_out) label_out->resize(cost.w, cost.h, -1);
    struct Node {
        float d;
        int i;
        bool operator>(const Node& o) const { return d > o.d || (d == o.d && i > o.i); }
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> q;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const int i = sources[s].first;
        if (i < 0 || cost[static_cast<std::size_t>(i)] >= 1e8f) continue;
        if (sources[s].second < dist[static_cast<std::size_t>(i)]) {
            dist[static_cast<std::size_t>(i)] = sources[s].second;
            if (label_out) (*label_out)[static_cast<std::size_t>(i)] = labels[s];
            q.push({ sources[s].second, i });
        }
    }
    while (!q.empty()) {
        const Node n = q.top();
        q.pop();
        if (n.d > dist[static_cast<std::size_t>(n.i)]) continue;
        const int x = n.i % w;
        const int y = n.i / w;
        const float c0 = cost[static_cast<std::size_t>(n.i)];
        for (int k = 0; k < 8; ++k) {
            const int nx = x + DX8[k];
            const int ny = y + DY8[k];
            if (!cost.inside(nx, ny)) continue;
            const int ni = ny * w + nx;
            const float c1 = cost[static_cast<std::size_t>(ni)];
            if (c1 >= 1e8f) continue;
            const float nd = n.d + 0.5f * (c0 + c1) * DD8[k];
            if (nd < dist[static_cast<std::size_t>(ni)]) {
                dist[static_cast<std::size_t>(ni)] = nd;
                if (label_out) (*label_out)[static_cast<std::size_t>(ni)] = (*label_out)[static_cast<std::size_t>(n.i)];
                q.push({ nd, ni });
            }
        }
    }
}

int cell_of(float x, float z, float spacing, int w, int h) {
    const int ix = std::clamp(static_cast<int>(x / spacing), 0, w - 1);
    const int iz = std::clamp(static_cast<int>(z / spacing), 0, h - 1);
    return iz * w + ix;
}

// Spatial hash of discs for overlap tests while accepting plots and streets.
struct DiscHash {
    float cell;
    std::unordered_map<std::int64_t, std::vector<std::array<float, 3>>> bins;
    explicit DiscHash(float c) : cell(c) {}
    static std::int64_t key(int a, int b) { return (static_cast<std::int64_t>(a) << 32) ^ static_cast<std::uint32_t>(b); }
    void add(float x, float z, float r) {
        bins[key(static_cast<int>(std::floor(x / cell)), static_cast<int>(std::floor(z / cell)))].push_back({ x, z, r });
    }
    bool hits(float x, float z, float r) const {
        const int cx = static_cast<int>(std::floor(x / cell));
        const int cz = static_cast<int>(std::floor(z / cell));
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                auto it = bins.find(key(cx + dx, cz + dz));
                if (it == bins.end()) continue;
                for (const auto& d : it->second) {
                    const float ex = d[0] - x;
                    const float ez = d[1] - z;
                    const float rr = d[2] + r;
                    if (ex * ex + ez * ez < rr * rr) return true;
                }
            }
        }
        return false;
    }
};

} // namespace

ParcelInfo parcel_at(float x, float z, float block_size, float strip_width, const Grid<std::uint8_t>& field_angle, float spacing) {
    const float bx = x / block_size;
    const float bz = z / block_size;
    const int ix = static_cast<int>(std::floor(bx));
    const int iz = static_cast<int>(std::floor(bz));
    float best = 1e30f;
    int bi = 0, bj = 0;
    float sx = 0.f, sz = 0.f;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            const std::uint32_t hh = hash2(ix + i, iz + j, SALT_PARCEL);
            const float px = static_cast<float>(ix + i) + 0.15f + 0.7f * unit(hh);
            const float pz = static_cast<float>(iz + j) + 0.15f + 0.7f * unit(rehash(hh, 1));
            const float d = (px - bx) * (px - bx) + (pz - bz) * (pz - bz);
            if (d < best) {
                best = d;
                bi = ix + i;
                bj = iz + j;
                sx = px * block_size;
                sz = pz * block_size;
            }
        }
    }
    ParcelInfo r{};
    // distance to the nearest Voronoi bisector, searched around the winning cell
    const float qx = sx / block_size, qz = sz / block_size;
    float edge = 1e30f;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            if (i == 0 && j == 0) continue;
            const std::uint32_t hh = hash2(bi + i, bj + j, SALT_PARCEL);
            const float ox = static_cast<float>(bi + i) + 0.15f + 0.7f * unit(hh);
            const float oz = static_cast<float>(bj + j) + 0.15f + 0.7f * unit(rehash(hh, 1));
            const float dx = ox - qx, dz = oz - qz;
            const float l = std::sqrt(dx * dx + dz * dz);
            edge = std::min(edge, (((qx + ox) * 0.5f - bx) * dx + ((qz + oz) * 0.5f - bz) * dz) / l);
        }
    }
    r.block_edge = edge * block_size;
    r.block_hash = hash2(bi, bj, SALT_PARCEL);
    const int tx = std::clamp(static_cast<int>(sx / spacing), 0, field_angle.w - 1);
    const int tz = std::clamp(static_cast<int>(sz / spacing), 0, field_angle.h - 1);
    const float angle = static_cast<float>(field_angle.at(tx, tz)) * (PI / 256.f) + (unit(rehash(r.block_hash, 2)) - 0.5f) * 0.25f;
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float lx = x - sx;
    const float lz = z - sz;
    const float u = lx * ca + lz * sa;
    const float v = -lx * sa + lz * ca;
    const float ws = strip_width * (0.6f + 0.8f * unit(rehash(r.block_hash, 3)));
    const float k = std::floor(v / ws);
    const std::uint32_t sh = hash2(r.block_hash, static_cast<std::int32_t>(k), SALT_PARCEL + 1);
    const float ls = ws * (2.f + 4.f * unit(sh));
    const float off = unit(rehash(sh, 1)) * ls;
    const float m = std::floor((u + off) / ls);
    r.parcel_hash = hash2(static_cast<std::int32_t>(sh), static_cast<std::int32_t>(m), SALT_PARCEL + 2);
    const float pu = (m + 0.5f) * ls - off;
    const float pv = (k + 0.5f) * ws;
    r.cx = sx + pu * ca - pv * sa;
    r.cz = sz + pu * sa + pv * ca;
    r.u = u - pu;
    r.v = v - pv;
    r.length = ls;
    r.width = ws;
    r.angle = angle;
    return r;
}

void Human::build_locations(const Terrain& t, const Ecology& e, const HumanParams& p, std::uint32_t seed) {
    const auto t0 = Clock::now();
    const int w = t.prepared.w;
    const int h = t.prepared.h;
    const float s = t.spacing;
    const float cell_km = s * 0.001f;

    travel_cost.resize(w, h);
    farm_suit.resize(w, h);
    const float terr_max = 0.08f + 0.42f * p.terracing;
    for (std::size_t i = 0; i < travel_cost.size(); ++i) {
        if (t.water_kind[i] != WATER_NONE) {
            travel_cost[i] = 1e9f;
            farm_suit[i] = 0.f;
            continue;
        }
        const float sl = e.slope[i];
        float c = cell_km / 4.f * (1.f + 9.f * sl + 60.f * std::max(0.f, sl - 0.25f));
        c += cell_km / 4.f * 0.5f * e.forest_potential[i];
        if (t.drainage_km2[i] > 60.f) c += 0.15f;
        travel_cost[i] = c;

        const float slope_fit = lerp(1.f, 0.3f, smoothstep(0.04f, 0.14f, sl)) * (1.f - smoothstep(terr_max * 0.75f, terr_max, sl));
        const float warm = smoothstep(0.f, 6.f, e.temperature[i]);
        const float moist = smoothstep(0.12f, 0.45f, e.aridity[i]);
        const float marsh = smoothstep(0.85f, 1.f, e.wetness[i]) * (1.f - smoothstep(0.004f, 0.015f, sl));
        const float alluvial = 0.3f * e.wetness[i] * (1.f - smoothstep(0.02f, 0.06f, sl));
        farm_suit[i] = saturate((slope_fit * warm * moist + alluvial) * (1.f - e.rock[i]) * (1.f - 0.6f * marsh));
    }
    distance_to(t.water_kind, WATER_SEA, s, sea_distance);

    // seeds on a jittered grid over land
    const float spacing_m = std::sqrt(p.location_km2) * 1000.f;
    std::vector<std::pair<int, float>> sources;
    std::vector<int> labels;
    locations.cx.clear();
    locations.cz.clear();
    const int gx = static_cast<int>(t.width_m() / spacing_m) + 1;
    const int gz = static_cast<int>(t.depth_m() / spacing_m) + 1;
    for (int j = 0; j < gz; ++j) {
        for (int i = 0; i < gx; ++i) {
            const std::uint32_t hh = hash2(i, j, seed ^ 0x51u);
            const float x = (static_cast<float>(i) + 0.2f + 0.6f * unit(hh)) * spacing_m;
            const float z = (static_cast<float>(j) + 0.2f + 0.6f * unit(rehash(hh, 1))) * spacing_m;
            if (x >= t.width_m() || z >= t.depth_m()) continue;
            const int ci = cell_of(x, z, s, w, h);
            if (t.water_kind[static_cast<std::size_t>(ci)] != WATER_NONE) continue;
            sources.emplace_back(ci, 0.f);
            labels.push_back(static_cast<int>(locations.cx.size()));
            locations.cx.push_back(x);
            locations.cz.push_back(z);
        }
    }
    Grid<float> dist;
    dijkstra(travel_cost, sources, labels, dist, &locations.id);
    const int n = locations.count();
    locations.land_km2.assign(static_cast<std::size_t>(n), 0.f);
    locations.farm_potential.assign(static_cast<std::size_t>(n), 0.f);
    const float ck2 = cell_km * cell_km;
    for (std::size_t i = 0; i < locations.id.size(); ++i) {
        const int l = locations.id[i];
        if (l < 0) continue;
        locations.land_km2[static_cast<std::size_t>(l)] += ck2;
        locations.farm_potential[static_cast<std::size_t>(l)] += ck2 * farm_suit[i];
    }
    locations_ms = ms_since(t0);
}

void Human::mock_state(const Terrain& t, WorldState& state, const std::vector<WorldState::Settlement>& named, float density) const {
    const int n = locations.count();
    state.locations.assign(static_cast<std::size_t>(n), WorldState::Location{});
    state.settlements = named;
    for (int l = 0; l < n; ++l) {
        auto& L = state.locations[static_cast<std::size_t>(l)];
        L.population = density * locations.farm_potential[static_cast<std::size_t>(l)];
        const std::uint32_t hh = hash2(l, 0, 0xab12u);
        L.agriculture = 0.35f + 0.3f * unit(hh);
        L.forestry = 0.45f + 0.35f * unit(rehash(hh, 1));
        L.wealth = 0.25f + 0.4f * unit(rehash(hh, 2));
        L.infrastructure = 0.4f;
        L.industry = 0.f;
    }
    for (const auto& st : named) {
        const int l = locations.at(st.x, st.z, t.spacing);
        if (l >= 0) state.locations[static_cast<std::size_t>(l)].population += st.population;
    }
}

void Human::build_settlements(const Terrain& t, const Ecology& e, const WorldState& st, const HumanParams& p, std::uint32_t seed) {
    const auto t0 = Clock::now();
    const int w = t.prepared.w;
    const int h = t.prepared.h;
    const float s = t.spacing;
    settlements.clear();

    // farmland around each point, for siting villages
    Grid<float> farm_near = farm_suit;
    box_blur(farm_near, std::max(1, static_cast<int>(1200.f / s)), 2);
    Grid<float> sea_near;
    sea_near.resize(w, h);
    for (std::size_t i = 0; i < sea_near.size(); ++i) sea_near[i] = t.water_kind[i] != WATER_NONE ? 1.f : 0.f;
    box_blur(sea_near, std::max(1, static_cast<int>(900.f / s)), 1);

    auto site_score = [&](float x, float z) {
        const int ci = cell_of(x, z, s, w, h);
        const std::size_t i = static_cast<std::size_t>(ci);
        if (t.water_kind[i] != WATER_NONE) return 0.f;
        const float flat = 1.f - smoothstep(0.04f, 0.22f, e.slope[i]);
        const float water = std::max(e.wetness[i], smoothstep(0.02f, 0.25f, sea_near[i]) * 0.8f);
        const float marsh = smoothstep(0.9f, 1.f, e.wetness[i]) * (1.f - smoothstep(0.004f, 0.02f, e.slope[i]));
        return farm_near[i] * flat * (0.45f + 0.55f * water) * (1.f - 0.7f * marsh);
    };

    // named settlements snap to the nearest dry, gentle ground
    for (const auto& n : st.settlements) {
        Settlement S;
        S.name = n.name;
        S.named = true;
        S.population = n.population;
        S.port = n.port;
        S.fortified = n.fortified;
        S.capital = n.capital;
        float bx = n.x, bz = n.z, bs = -1.f;
        for (int dz = -6; dz <= 6; ++dz) {
            for (int dx = -6; dx <= 6; ++dx) {
                const float x = n.x + static_cast<float>(dx) * s;
                const float z = n.z + static_cast<float>(dz) * s;
                if (x < 0 || z < 0 || x >= t.width_m() || z >= t.depth_m()) continue;
                const int ci = cell_of(x, z, s, w, h);
                if (t.water_kind[static_cast<std::size_t>(ci)] != WATER_NONE) continue;
                const float sc = (1.f - smoothstep(0.03f, 0.3f, e.slope[static_cast<std::size_t>(ci)])) - 0.02f * std::sqrt(static_cast<float>(dx * dx + dz * dz));
                if (sc > bs) {
                    bs = sc;
                    bx = x;
                    bz = z;
                }
            }
        }
        S.x = bx;
        S.z = bz;
        S.location = locations.at(bx, bz, s);
        S.seed = hash2(static_cast<std::int32_t>(bx), static_cast<std::int32_t>(bz), seed ^ SALT_VILLAGE);
        settlements.push_back(std::move(S));
    }

    // a port's centre is its harbour, on the shore nearest its site
    for (Settlement& S : settlements) {
        if (!S.port) continue;
        const int r = static_cast<int>(3000.f / s);
        const int cx = static_cast<int>(S.x / s);
        const int cz = static_cast<int>(S.z / s);
        float best = 1e30f;
        for (int z = cz - r; z <= cz + r; ++z) {
            for (int x = cx - r; x <= cx + r; ++x) {
                if (!t.water_kind.inside(x, z) || t.water_kind.at(x, z) != WATER_NONE) continue;
                float wx = 0.f, wz = 0.f;
                int wet = 0;
                for (int k = 0; k < 8; ++k) {
                    if (t.water_kind.inside(x + DX8[k], z + DY8[k]) && t.water_kind.at(x + DX8[k], z + DY8[k]) == WATER_SEA) {
                        wx += static_cast<float>(DX8[k]);
                        wz += static_cast<float>(DY8[k]);
                        ++wet;
                    }
                }
                if (wet == 0) continue;
                const float d = std::hypot(static_cast<float>(x - cx), static_cast<float>(z - cz));
                if (d < best) {
                    best = d;
                    S.port_x = (static_cast<float>(x) + 0.5f) * s;
                    S.port_z = (static_cast<float>(z) + 0.5f) * s;
                    S.port_angle = std::atan2(wz, wx);
                    S.has_port_site = true;
                }
            }
        }
        if (S.has_port_site) {
            S.x = S.port_x;
            S.z = S.port_z;
            S.location = locations.at(S.x, S.z, s);
        }
    }

    // village sites: best-first with a minimum spacing, independent of population
    struct Cand {
        float x, z, score;
        std::uint32_t hash;
    };
    std::vector<Cand> cands;
    const float cs = p.village_spacing * 0.5f;
    const int nx = static_cast<int>(t.width_m() / cs);
    const int nz = static_cast<int>(t.depth_m() / cs);
    for (int j = 0; j < nz; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::uint32_t hh = hash2(i, j, seed ^ SALT_VILLAGE);
            const float x = (static_cast<float>(i) + 0.15f + 0.7f * unit(hh)) * cs;
            const float z = (static_cast<float>(j) + 0.15f + 0.7f * unit(rehash(hh, 1))) * cs;
            const float sc = site_score(x, z) * (0.8f + 0.4f * unit(rehash(hh, 2)));
            if (sc > 0.05f) cands.push_back({ x, z, sc, hh });
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score || (a.score == b.score && a.hash < b.hash); });
    DiscHash taken(p.village_spacing);
    for (const auto& S : settlements) taken.add(S.x, S.z, p.village_spacing * (0.6f + 0.25f * std::log10(std::max(10.f, S.population))));
    std::vector<std::vector<int>> per_loc(static_cast<std::size_t>(locations.count()));
    std::vector<Cand> villages;
    for (const Cand& c : cands) {
        if (taken.hits(c.x, c.z, p.village_spacing * 0.5f)) continue;
        taken.add(c.x, c.z, p.village_spacing * 0.5f);
        const int l = locations.at(c.x, c.z, s);
        if (l < 0) continue;
        per_loc[static_cast<std::size_t>(l)].push_back(static_cast<int>(villages.size()));
        villages.push_back(c);
    }

    // rural people fill a location's villages best-first
    std::vector<float> named_pop(static_cast<std::size_t>(locations.count()), 0.f);
    for (const auto& S : settlements)
        if (S.location >= 0) named_pop[static_cast<std::size_t>(S.location)] += S.population;
    for (int l = 0; l < locations.count(); ++l) {
        if (static_cast<std::size_t>(l) >= st.locations.size()) break;
        const float rural = std::max(0.f, st.locations[static_cast<std::size_t>(l)].population - named_pop[static_cast<std::size_t>(l)]);
        const auto& list = per_loc[static_cast<std::size_t>(l)];
        const int count = std::min(static_cast<int>(list.size()), static_cast<int>(std::ceil(rural / p.people_per_village)));
        float total = 0.f;
        for (int k = 0; k < count; ++k) total += villages[static_cast<std::size_t>(list[static_cast<std::size_t>(k)])].score;
        for (int k = 0; k < count; ++k) {
            const Cand& c = villages[static_cast<std::size_t>(list[static_cast<std::size_t>(k)])];
            Settlement S;
            S.x = c.x;
            S.z = c.z;
            S.score = c.score;
            S.population = rural * c.score / std::max(total, 1e-6f);
            S.location = l;
            S.seed = hash2(static_cast<std::int32_t>(c.x), static_cast<std::int32_t>(c.z), seed ^ SALT_VILLAGE);
            settlements.push_back(std::move(S));
        }
    }

    settlements_ms = ms_since(t0);
}

void Human::build_layouts(const Terrain& t, const WorldState& st, const HumanParams& p, const std::vector<std::vector<float>>& road_points) {
    const auto t0 = Clock::now();
    const float s = t.spacing;
    buildings.clear();
    const float era = st.era;

    std::vector<std::array<float, 4>> road_box(road_points.size());
    for (std::size_t ri = 0; ri < road_points.size(); ++ri) {
        auto& bx = road_box[ri];
        bx = { 1e30f, 1e30f, -1e30f, -1e30f };
        for (std::size_t k = 0; k + 1 < road_points[ri].size(); k += 2) {
            bx[0] = std::min(bx[0], road_points[ri][k]);
            bx[1] = std::min(bx[1], road_points[ri][k + 1]);
            bx[2] = std::max(bx[2], road_points[ri][k]);
            bx[3] = std::max(bx[3], road_points[ri][k + 1]);
        }
    }
    std::vector<std::uint64_t> keys(settlements.size(), 0);
    std::vector<char> fresh(settlements.size(), 0);
    // each settlement writes only itself, so the layouts don't depend on scheduling
    parallel_ranges(static_cast<int>(settlements.size()), [&](int first, int last) {
        for (std::size_t si = static_cast<std::size_t>(first); si < static_cast<std::size_t>(last); ++si) {
            Settlement& S = settlements[si];
            S.streets.clear();
            S.plots.clear();
            S.built = 0;
            if (S.population < 20.f) continue;
            const float pph = p.people_per_house * (S.population > 3000.f ? 1.6f : 1.f) * (era >= 3.f ? 1.4f : 1.f);
            const int need = static_cast<int>(std::ceil(S.population / pph));
            const float plot_area = p.house_spacing * p.house_spacing * 1.6f;
            // grow the layout for comfortably more plots than needed, rounded up to a power of two so
            // a modest change in population re-grows nothing
            const float r_need = std::sqrt(static_cast<float>(need) * plot_area * 2.2f / PI) + 60.f;
            float R = 120.f;
            while (R < r_need * 1.25f) R *= 1.41421356f;
            S.layout_radius = R;
            S.radius = r_need;
            const float band = SHORE_BAND * R;
            auto shore_at = [&](float x, float z) { return std::min(sea_distance.bilinear(x / s - 0.5f, z / s - 0.5f), band); };
            const float shore0 = shore_at(S.x, S.z);
            auto rank_at = [&](float x, float z, float netd) { return netd + SHORE_PULL * (shore_at(x, z) - shore0); };

            // --- streets: grown best-first by network distance, so inner streets never depend on R ---
            struct Branch {
                float x, z, angle, dist;
                int level;
                std::uint32_t id;
                float budget;
            };
            auto cmp = [](const Branch& a, const Branch& b) { return a.dist > b.dist || (a.dist == b.dist && a.id > b.id); };
            std::priority_queue<Branch, std::vector<Branch>, decltype(cmp)> open(cmp);
            DiscHash street_hash(40.f);
            const float step = 20.f;
            // roads through town become its main streets, and side streets leave them as they leave main streets
            std::vector<Branch> road_branches;
            for (std::size_t ri = 0; ri < road_points.size(); ++ri) {
                const auto& bx = road_box[ri];
                if (bx[0] > S.x + R || bx[2] < S.x - R || bx[1] > S.z + R || bx[3] < S.z - R) continue;
                const auto& rp = road_points[ri];
                Street road;
                road.level = 0;
                road.width = 7.f;
                road.road = true;
                for (std::size_t k = 0; k + 1 < rp.size(); k += 2) {
                    if (std::hypot(rp[k] - S.x, rp[k + 1] - S.z) < R) {
                        road.x.push_back(rp[k]);
                        road.z.push_back(rp[k + 1]);
                    } else if (!road.x.empty()) {
                        break;
                    }
                }
                const std::size_t n = road.x.size();
                if (n < 2) continue;
                // network distance runs both ways from the road's point nearest the centre
                std::vector<float> cum(n, 0.f);
                std::size_t near = 0;
                float best_d = 1e30f;
                for (std::size_t k = 0; k < n; ++k) {
                    if (k > 0) cum[k] = cum[k - 1] + std::hypot(road.x[k] - road.x[k - 1], road.z[k] - road.z[k - 1]);
                    const float d = std::hypot(road.x[k] - S.x, road.z[k] - S.z);
                    if (d < best_d) {
                        best_d = d;
                        near = k;
                    }
                }
                if (best_d >= 150.f) continue;
                road.rank.resize(n);
                float next_spawn = 40.f;
                for (std::size_t k = 0; k < n; ++k) {
                    const float netd = best_d + std::fabs(cum[k] - cum[near]);
                    road.rank[k] = rank_at(road.x[k], road.z[k], netd);
                    street_hash.add(road.x[k], road.z[k], 4.f);
                    if (k == 0 || k + 1 == n || cum[k] < next_spawn) continue;
                    const std::uint32_t hk = hash2(static_cast<std::int32_t>(road.x[k]), static_cast<std::int32_t>(road.z[k]), S.seed ^ SALT_STREET);
                    next_spawn = cum[k] + 70.f + 60.f * unit(hk);
                    const float a = std::atan2(road.z[k + 1] - road.z[k - 1], road.x[k + 1] - road.x[k - 1]);
                    for (int side = -1; side <= 1; side += 2) {
                        const std::uint32_t ch = rehash(hk, static_cast<std::uint32_t>(side + 2));
                        if (unit(ch) > 0.72f) continue;
                        const float ca = a + static_cast<float>(side) * (PI * 0.5f + (unit(rehash(ch, 1)) - 0.5f) * 0.5f);
                        road_branches.push_back({ road.x[k], road.z[k], ca, netd, 1, ch, 250.f + 450.f * unit(rehash(ch, 2)) });
                    }
                }
                S.streets.push_back(std::move(road));
            }
            // a settlement whose site, size class and roads are unchanged keeps its exact layout
            std::uint64_t key = fnv1a(FNV_BASIS, &S.seed, sizeof S.seed);
            for (const float v : { S.x, S.z, R, p.house_spacing, p.street_wander }) key = fnv1a(key, &v, sizeof v);
            for (const Street& rs : S.streets) {
                key = fnv1a(key, rs.x.data(), rs.x.size() * sizeof(float));
                key = fnv1a(key, rs.z.data(), rs.z.size() * sizeof(float));
            }
            keys[si] = key;
            if (const auto it = layout_cache.find(key); it != layout_cache.end()) {
                S.streets = it->second.streets;
                S.plots = it->second.plots;
            } else {
                fresh[si] = 1;
                const int mains = 3 + static_cast<int>(S.seed % 3U);
                for (int m = 0; m < mains; ++m) {
                    const float a = 2.f * PI * (static_cast<float>(m) + 0.35f * unit(rehash(S.seed, static_cast<std::uint32_t>(m)))) / static_cast<float>(mains);
                    open.push({ S.x, S.z, a, 0.f, 0, rehash(S.seed, 100U + static_cast<std::uint32_t>(m)), R });
                }
                for (const Branch& b : road_branches) open.push(b);
                // lanes keep branching until they run into each other, so the network fills the disc
                const int max_streets = 1000 + static_cast<int>(R * R / 1000.f);
                int guard = 0;
                while (!open.empty() && guard++ < max_streets) {
                    Branch b = open.top();
                    open.pop();
                    Street str;
                    str.level = b.level;
                    str.width = b.level == 0 ? 6.f : (b.level == 1 ? 4.5f : 3.5f);
                    str.x.push_back(b.x);
                    str.z.push_back(b.z);
                    str.rank.push_back(rank_at(b.x, b.z, b.dist));
                    float x = b.x, z = b.z, a = b.angle, d = b.dist, len = 0.f;
                    const float spawn_every = 70.f + 60.f * unit(rehash(b.id, 7));
                    float next_spawn = spawn_every * (0.5f + 0.5f * unit(rehash(b.id, 8)));
                    int k = 0;
                    while (len < b.budget) {
                        const std::uint32_t sh = rehash(b.id, 1000U + static_cast<std::uint32_t>(k));
                        a += (unit(sh) - 0.5f) * 0.5f * p.street_wander;
                        // try straight, then turn away from steep ground
                        bool moved = false;
                        for (int tr = 0; tr < 5 && !moved; ++tr) {
                            const float ta = a + (tr == 0 ? 0.f : (tr % 2 ? 1.f : -1.f) * 0.45f * static_cast<float>((tr + 1) / 2));
                            const float nx = x + std::cos(ta) * step;
                            const float nz = z + std::sin(ta) * step;
                            if (nx < 0 || nz < 0 || nx >= t.width_m() || nz >= t.depth_m()) continue;
                            const int ci = cell_of(nx, nz, s, t.prepared.w, t.prepared.h);
                            if (t.water_kind[static_cast<std::size_t>(ci)] != WATER_NONE) continue;
                            if (t.slope_at(nx, nz) > 0.32f) continue;
                            if (std::hypot(nx - S.x, nz - S.z) > R) continue;
                            a = ta;
                            x = nx;
                            z = nz;
                            moved = true;
                        }
                        if (!moved) break;
                        len += step;
                        d += step;
                        ++k;
                        const bool near_other = street_hash.hits(x, z, b.level == 0 ? 6.f : 10.f);
                        str.x.push_back(x);
                        str.z.push_back(z);
                        str.rank.push_back(rank_at(x, z, d));
                        if (near_other && k > 2) break;
                        if (len >= next_spawn) {
                            next_spawn += spawn_every;
                            for (int side = -1; side <= 1; side += 2) {
                                const std::uint32_t ch = rehash(b.id, 2000U + static_cast<std::uint32_t>(k * 2 + (side > 0)));
                                if (unit(ch) > 0.72f) continue;
                                const float ca = a + static_cast<float>(side) * (PI * 0.5f + (unit(rehash(ch, 1)) - 0.5f) * 0.5f);
                                const float budget = b.level == 0 ? 250.f + 450.f * unit(rehash(ch, 2)) : 90.f + 200.f * unit(rehash(ch, 2));
                                open.push({ x, z, ca, d, std::min(b.level + 1, 2), ch, budget });
                            }
                        }
                    }
                    if (str.x.size() >= 2) {
                        for (std::size_t q = 1; q < str.x.size(); ++q) street_hash.add(str.x[q], str.z[q], str.width * 0.5f);
                        S.streets.push_back(std::move(str));
                    }
                }

                // --- plots along both sides of every street, accepted in order of rank ---
                struct Cand {
                    Plot plot;
                    float priority;
                };
                std::vector<Cand> cands;
                for (const Street& str : S.streets) {
                    float along = 0.f;
                    float next = p.house_spacing * 0.5f;
                    for (std::size_t q = 0; q + 1 < str.x.size(); ++q) {
                        const float sx = str.x[q + 1] - str.x[q];
                        const float sz = str.z[q + 1] - str.z[q];
                        const float sl = std::hypot(sx, sz);
                        if (sl < 1e-3f) continue;
                        const float dx = sx / sl, dz = sz / sl;
                        while (next <= along + sl) {
                            const float f = (next - along) / sl;
                            const float px = str.x[q] + sx * f;
                            const float pz = str.z[q] + sz * f;
                            const float rk = str.rank[q] + (str.rank[q + 1] - str.rank[q]) * f;
                            for (int side = -1; side <= 1; side += 2) {
                                for (int row = 0; row < 2; ++row) {
                                    const std::uint32_t hh = hash2(static_cast<std::int32_t>(px * 4.f), static_cast<std::int32_t>(pz * 4.f), SALT_PLOT + static_cast<std::uint32_t>(side + 2 + row * 4));
                                    const float wdt = p.house_spacing * (0.62f + 0.25f * unit(hh));
                                    const float dep = p.house_spacing * (0.55f + 0.3f * unit(rehash(hh, 1)));
                                    const float off = str.width * 0.5f + 1.5f + dep * 0.5f + static_cast<float>(row) * (dep + 3.f);
                                    Plot pl;
                                    pl.x = px - dz * off * static_cast<float>(side);
                                    pl.z = pz + dx * off * static_cast<float>(side);
                                    pl.angle = std::atan2(dz, dx);
                                    pl.width = wdt;
                                    pl.depth = dep;
                                    pl.centrality = rk + off;
                                    pl.hash = hh;
                                    pl.row = static_cast<std::uint8_t>(row);
                                    const float pr = rk + off * 0.5f + 8.f * unit(rehash(hh, 2)) + (row ? R * 0.22f : 0.f) + static_cast<float>(str.level) * 12.f;
                                    cands.push_back({ pl, pr });
                                }
                            }
                            next += p.house_spacing * (0.85f + 0.3f * unit(hash2(static_cast<std::int32_t>(px), static_cast<std::int32_t>(pz), SALT_PLOT)));
                        }
                        along += sl;
                    }
                }
                std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                    return a.priority < b.priority || (a.priority == b.priority && a.plot.hash < b.plot.hash);
                });
                DiscHash plot_hash(30.f);
                for (const Cand& c : cands) {
                    const Plot& pl = c.plot;
                    const float rad = 0.5f * std::max(pl.width, pl.depth) * 0.92f;
                    if (plot_hash.hits(pl.x, pl.z, rad)) continue;
                    if (street_hash.hits(pl.x, pl.z, rad * 0.75f)) continue;
                    if (pl.x < 0 || pl.z < 0 || pl.x >= t.width_m() || pl.z >= t.depth_m()) continue;
                    const int ci = cell_of(pl.x, pl.z, s, t.prepared.w, t.prepared.h);
                    if (t.water_kind[static_cast<std::size_t>(ci)] != WATER_NONE) continue;
                    if (t.height_at(pl.x, pl.z) < t.water_level[static_cast<std::size_t>(ci)] + 0.8f) continue;
                    if (t.slope_at(pl.x, pl.z) > 0.45f) continue;
                    plot_hash.add(pl.x, pl.z, rad);
                    S.plots.push_back(pl);
                }
            }
            S.built = std::min(static_cast<int>(S.plots.size()), need);
            if (S.built > 0) {
                float maxc = 0.f;
                for (int q = 0; q < S.built; ++q) maxc = std::max(maxc, S.plots[static_cast<std::size_t>(q)].centrality);
                S.radius = maxc;
            }
        }
    }, 4);
    std::unordered_map<std::uint64_t, CachedLayout> next;
    layouts_reused = 0;
    for (std::size_t si = 0; si < settlements.size(); ++si) {
        if (keys[si] == 0) continue;
        layouts_reused += fresh[si] ? 0 : 1;
        next[keys[si]] = { settlements[si].streets, settlements[si].plots };
    }
    layout_cache.swap(next);

    // --- buildings: what stands on each plot follows its centrality, the town's size and era ---
    for (std::size_t si = 0; si < settlements.size(); ++si) {
        const Settlement& S = settlements[si];
        if (S.built == 0) continue;
        const WorldState::Location* L = (S.location >= 0 && static_cast<std::size_t>(S.location) < st.locations.size()) ? &st.locations[static_cast<std::size_t>(S.location)] : nullptr;
        const float wealth = L ? L->wealth : 0.4f;
        const float industry = L ? L->industry : 0.f;
        const float R = std::max(S.radius, 40.f);
        int churches = 0;
        const int want_churches = 1 + static_cast<int>(S.population / 4000.f);
        for (int q = 0; q < S.built; ++q) {
            const Plot& pl = S.plots[static_cast<std::size_t>(q)];
            const float c = pl.centrality / R;
            const float u = unit(rehash(pl.hash, 11));
            int kind;
            float wmul = 1.f, dmul = 1.f;
            if (q == 0 && S.population > 120.f) {
                kind = era < 0.7f ? B_TEMPLE : B_CHURCH;
                ++churches;
                wmul = 1.1f;
                dmul = 1.7f;
            } else if (churches < want_churches && u < 0.04f && c < 0.8f) {
                kind = era < 0.7f ? B_TEMPLE : B_CHURCH;
                ++churches;
                dmul = 1.6f;
            } else if (S.fortified && q == 1) {
                kind = B_TOWER;
            } else if (industry > 0.15f && era >= 2.6f && c > 0.55f && u < industry * 0.22f) {
                kind = B_FACTORY;
                wmul = 1.7f;
                dmul = 1.9f;
            } else if (S.population > 2500.f && c < 0.38f) {
                kind = (era >= 3.6f && u < 0.55f) ? B_APARTMENT : B_TOWNHOUSE;
            } else if (S.population > 800.f && c < 0.7f) {
                kind = u < 0.75f ? B_HOUSE : B_TOWNHOUSE;
            } else if (u < 0.06f + 0.12f * wealth && c > 0.5f) {
                kind = B_VILLA;
                wmul = 1.35f;
                dmul = 1.3f;
            } else if (u < 0.2f && (pl.row == 1 || c > 0.6f)) {
                kind = B_BARN;
                dmul = 1.25f;
            } else {
                kind = u < 0.55f ? B_COTTAGE : B_HOUSE;
            }
            Building b;
            b.x = pl.x;
            b.z = pl.z;
            b.angle = pl.angle;
            b.width = pl.width * wmul;
            b.depth = pl.depth * dmul;
            b.kind = kind;
            b.settlement = static_cast<int>(si);
            b.hash = pl.hash;
            b.lit = 0.2f + 0.5f * wealth;
            buildings.push_back(b);
        }

        // walls around the old core of a fortified town, with towers
        if (S.fortified && S.built > 30) {
            const int core = std::min(S.built, 500);
            float wr = 0.f;
            for (int q = 0; q < core; ++q) wr = std::max(wr, std::hypot(S.plots[static_cast<std::size_t>(q)].x - S.x, S.plots[static_cast<std::size_t>(q)].z - S.z));
            wr += 14.f;
            const int segs = std::max(12, static_cast<int>(2.f * PI * wr / 11.f));
            for (int q = 0; q < segs; ++q) {
                const float a = 2.f * PI * static_cast<float>(q) / static_cast<float>(segs);
                const float rr = wr * (1.f + 0.08f * noise::gradient(std::cos(a) * 2.f, std::sin(a) * 2.f, S.seed));
                const float x = S.x + std::cos(a) * rr;
                const float z = S.z + std::sin(a) * rr;
                const int ci = cell_of(x, z, s, t.prepared.w, t.prepared.h);
                if (t.water_kind[static_cast<std::size_t>(ci)] != WATER_NONE) continue;
                Building b{ x, z, a + PI * 0.5f, 11.5f, 2.5f, (q % 6 == 0) ? B_TOWER : B_WALL, static_cast<int>(si), hash2(q, 0, S.seed), 0.f };
                if (b.kind == B_TOWER) b.width = b.depth = 7.f;
                buildings.push_back(b);
            }
        }

        // harbour: piers out from the shore, warehouses behind, cranes once industrial
        if (S.port && S.has_port_site) {
            const int piers = std::clamp(static_cast<int>(1.f + S.population / 6000.f), 1, 6);
            const float ca = std::cos(S.port_angle), sa = std::sin(S.port_angle);
            for (int q = 0; q < piers; ++q) {
                const float lat = (static_cast<float>(q) - 0.5f * static_cast<float>(piers - 1)) * 45.f;
                const float bx = S.port_x - sa * lat;
                const float bz = S.port_z + ca * lat;
                const float len = 50.f + 30.f * unit(hash2(q, 1, S.seed));
                for (int k = 0; k < static_cast<int>(len / 10.f); ++k) {
                    const float x = bx + ca * (10.f * static_cast<float>(k) + 5.f);
                    const float z = bz + sa * (10.f * static_cast<float>(k) + 5.f);
                    buildings.push_back({ x, z, S.port_angle, 10.5f, 5.f, B_PIER, static_cast<int>(si), hash2(q, k, S.seed), 0.f });
                }
                if (era >= 2.8f) {
                    buildings.push_back({ bx + ca * (len - 8.f) - sa * 6.f, bz + sa * (len - 8.f) + ca * 6.f, S.port_angle, 6.f, 6.f, B_CRANE, static_cast<int>(si), hash2(q, 99, S.seed), 0.f });
                }
                buildings.push_back({ bx - ca * 18.f, bz - sa * 18.f, S.port_angle + PI * 0.5f, 26.f, 14.f, B_WAREHOUSE, static_cast<int>(si), hash2(q, 98, S.seed), 0.1f });
            }
            if (S.population > 4000.f) {
                const float len = 90.f;
                buildings.push_back({ S.port_x + ca * len + sa * 70.f, S.port_z + sa * len - ca * 70.f, 0.f, 6.f, 6.f, B_LIGHTHOUSE, static_cast<int>(si), hash2(7, 7, S.seed), 1.f });
            }
        }
    }
    layouts_ms = ms_since(t0);
}

void Human::build_land_use(const Terrain& t, const Ecology& e, const WorldState& st, const HumanParams& p, std::uint32_t seed) {
    const auto t0 = Clock::now();
    const int w = t.prepared.w;
    const int h = t.prepared.h;
    const float s = t.spacing;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    const float cell_km2 = s * s * 1e-6f;

    // built-up density from the standing buildings
    urban.resize(w, h, 0.f);
    for (const Building& b : buildings) {
        const int ci = cell_of(b.x, b.z, s, w, h);
        urban[static_cast<std::size_t>(ci)] += b.width * b.depth;
    }
    for (std::size_t i = 0; i < n; ++i) urban[i] = saturate(urban[i] / (s * s * 0.3f));
    box_blur(urban, 1, 1);
    for (std::size_t i = 0; i < n; ++i) urban[i] = saturate(urban[i] * 2.2f);

    // access: travel time from the nearest settlement, larger towns reaching further
    std::vector<std::pair<int, float>> src;
    std::vector<int> labels;
    for (std::size_t si = 0; si < settlements.size(); ++si) {
        const Settlement& S = settlements[si];
        if (S.population <= 0.f) continue;
        src.emplace_back(cell_of(S.x, S.z, s, w, h), -0.35f * std::log2(std::max(S.population, 60.f) / 60.f));
        labels.push_back(static_cast<int>(si));
    }
    dijkstra(travel_cost, src, labels, access, nullptr);

    // rank each location's land by farm value; the population decides how far down the list farms reach
    const int L = locations.count();
    farm_rank.assign(static_cast<std::size_t>(L), {});
    access_rank.assign(static_cast<std::size_t>(L), {});
    std::vector<float> value(n, 0.f);
    std::vector<float> pvalue(n, 0.f);
    for (std::size_t i = 0; i < n; ++i) {
        const int l = locations.id[i];
        if (l < 0) continue;
        const float a = access[i]; // negative near large towns, which reach further
        value[i] = farm_suit[i] * std::exp(-a / p.access_scale);
        const float sl = e.slope[i];
        pvalue[i] = (1.f - smoothstep(0.35f, 0.6f, sl)) * smoothstep(0.08f, 0.3f, e.aridity[i]) * (1.f - e.rock[i]) * std::exp(-a / (p.access_scale * 1.6f));
        farm_rank[static_cast<std::size_t>(l)].push_back(static_cast<int>(i));
        access_rank[static_cast<std::size_t>(l)].push_back(static_cast<int>(i));
    }
    cultivated.resize(w, h, 0.f);
    pasture.resize(w, h, 0.f);
    forest.resize(w, h, 0.f);
    Grid<float> retention;
    retention.resize(w, h, 1.f);
    parallel_ranges(L, [&](int b, int e2) {
        for (int l = b; l < e2; ++l) {
            auto& fr = farm_rank[static_cast<std::size_t>(l)];
            std::sort(fr.begin(), fr.end(), [&](int a, int c) { return value[static_cast<std::size_t>(a)] > value[static_cast<std::size_t>(c)] || (value[static_cast<std::size_t>(a)] == value[static_cast<std::size_t>(c)] && a < c); });
            const WorldState::Location loc = static_cast<std::size_t>(l) < st.locations.size() ? st.locations[static_cast<std::size_t>(l)] : WorldState::Location{};
            const float need_km2 = loc.population * p.hectares_per_person * (1.25f - 0.5f * loc.agriculture) * 0.01f;
            float cum = 0.f;
            for (int i : fr) {
                const std::size_t ii = static_cast<std::size_t>(i);
                if (farm_suit[ii] < 0.05f) break;
                const float area = cell_km2 * (1.f - urban[ii]);
                float v;
                if (cum < need_km2) v = 1.f;
                else if (cum < need_km2 * 1.25f) v = 1.f - (cum - need_km2) / (need_km2 * 0.25f);
                else break;
                cultivated[ii] = v * (1.f - urban[ii]);
                cum += area * v;
            }
            // grazing on what's left, ranked by its own value
            std::vector<int> pr;
            pr.reserve(fr.size());
            for (int i : fr)
                if (cultivated[static_cast<std::size_t>(i)] < 0.5f) pr.push_back(i);
            std::sort(pr.begin(), pr.end(), [&](int a, int c) { return pvalue[static_cast<std::size_t>(a)] > pvalue[static_cast<std::size_t>(c)] || (pvalue[static_cast<std::size_t>(a)] == pvalue[static_cast<std::size_t>(c)] && a < c); });
            const float need_p = loc.population * p.pasture_per_person * 0.01f;
            cum = 0.f;
            for (int i : pr) {
                const std::size_t ii = static_cast<std::size_t>(i);
                if (cum >= need_p * 1.2f || pvalue[ii] < 0.02f) break;
                const float v = cum < need_p ? 1.f : 1.f - (cum - need_p) / (need_p * 0.2f);
                pasture[ii] = v * (1.f - cultivated[ii]);
                cum += cell_km2 * v;
            }
            // woods are cut from the most accessible land first
            auto& ar = access_rank[static_cast<std::size_t>(l)];
            std::sort(ar.begin(), ar.end(), [&](int a, int c) { return access[static_cast<std::size_t>(a)] < access[static_cast<std::size_t>(c)] || (access[static_cast<std::size_t>(a)] == access[static_cast<std::size_t>(c)] && a < c); });
            const float cut = 1.f - loc.forestry;
            const float count = static_cast<float>(ar.size());
            for (std::size_t k = 0; k < ar.size(); ++k) {
                const float rank = static_cast<float>(k) / std::max(count, 1.f);
                retention[static_cast<std::size_t>(ar[k])] = smoothstep(cut - 0.12f, cut + 0.12f, rank);
            }
        }
    }, 1);
    for (std::size_t i = 0; i < n; ++i) {
        const float keep = std::max(retention[i], 0.12f * e.rock[i]);
        forest[i] = e.forest_potential[i] * (1.f - cultivated[i]) * (1.f - 0.75f * pasture[i]) * (1.f - urban[i]) * keep;
    }

    // crops and field orientation
    crop.resize(w, h, 0);
    field_angle.resize(w, h, 0);
    const float era = st.era;
    parallel_rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            const float T = e.temperature[i];
            const float ai = e.aridity[i];
            const float wet = e.wetness[i];
            const float sl = e.slope[i];
            const float a = access.empty() ? 9.f : access[i];
            int c1 = CROP_GRAIN, c2 = CROP_BARLEY;
            if (T > 20.f && ai > 1.0f) {
                c1 = sl > 0.12f ? CROP_TEA : (wet > 0.35f ? CROP_RICE : CROP_SUGARCANE);
                c2 = CROP_MAIZE;
            } else if (ai < 0.3f) {
                c1 = CROP_GRAIN;
                c2 = CROP_ORCHARD;
            } else if (T > 12.5f) {
                if (sl > 0.09f) {
                    c1 = CROP_OLIVE;
                    c2 = CROP_VINEYARD;
                } else if (wet > 0.6f && sl < 0.012f && era >= 1.f) {
                    c1 = era >= 2.5f ? CROP_COTTON : CROP_RICE;
                    c2 = CROP_GRAIN;
                } else {
                    c1 = CROP_GRAIN;
                    c2 = sl > 0.035f ? CROP_VINEYARD : (a < 0.6f ? CROP_GARDEN : CROP_BARLEY);
                }
            } else if (T > 6.f) {
                c1 = CROP_GRAIN;
                c2 = wet > 0.5f ? CROP_HAY : (sl > 0.08f ? CROP_ORCHARD : CROP_BARLEY);
                if (era >= 3.f && T > 9.f) c2 = CROP_MAIZE;
            } else {
                c1 = CROP_HAY;
                c2 = CROP_BARLEY;
            }
            crop[i] = static_cast<std::uint8_t>(c1 | (c2 << 4));

            float ang;
            const float gx = t.prepared.clamped(x + 1, y) - t.prepared.clamped(x - 1, y);
            const float gz = t.prepared.clamped(x, y + 1) - t.prepared.clamped(x, y - 1);
            if (sl > 0.035f) {
                ang = std::atan2(gz, gx) + PI * 0.5f; // along the contour: terraces
            } else {
                const float wx = (static_cast<float>(x) + 0.5f) * s;
                const float wz = (static_cast<float>(y) + 0.5f) * s;
                ang = PI * noise::fbm(wx / 9000.f, wz / 9000.f, 2, seed + 301);
            }
            ang = std::fmod(ang, PI);
            if (ang < 0.f) ang += PI;
            field_angle[i] = static_cast<std::uint8_t>(std::min(255.f, ang / PI * 256.f));
        }
    });
    land_use_ms = ms_since(t0);
}

}
