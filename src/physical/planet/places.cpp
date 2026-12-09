#include "planet.h"

#include "../core/hash.h"
#include "../core/noise.h"
#include "../network.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <queue>

namespace rota::physical::planet {

using noise::lerp;
using noise::saturate;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr int BIN_PX = 16;              // seat and location bins, in sim pixels
constexpr double ROAD_STEP = 250.0;     // metres between a trunk road's refined points
constexpr int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

void chaikin(std::vector<double>& x, std::vector<double>& z) {
    if (x.size() < 3) return;
    std::vector<double> nx{ x.front() }, nz{ z.front() };
    for (std::size_t i = 0; i + 1 < x.size(); ++i) {
        nx.push_back(0.75 * x[i] + 0.25 * x[i + 1]);
        nz.push_back(0.75 * z[i] + 0.25 * z[i + 1]);
        nx.push_back(0.25 * x[i] + 0.75 * x[i + 1]);
        nz.push_back(0.25 * z[i] + 0.75 * z[i + 1]);
    }
    nx.push_back(x.back());
    nz.push_back(z.back());
    x.swap(nx);
    z.swap(nz);
}

void resample(std::vector<double>& x, std::vector<double>& z, double step) {
    if (x.size() < 2) return;
    double total = 0.0;
    for (std::size_t i = 1; i < x.size(); ++i) total += std::hypot(x[i] - x[i - 1], z[i] - z[i - 1]);
    const int n = std::max(1, static_cast<int>(std::round(total / step)));
    const double seg = total / n;
    std::vector<double> nx{ x.front() }, nz{ z.front() };
    std::size_t i = 1;
    double acc = 0.0, want = seg;
    for (int k = 1; k < n; ++k, want += seg) {
        for (; i < x.size(); ++i) {
            const double l = std::hypot(x[i] - x[i - 1], z[i] - z[i - 1]);
            if (acc + l >= want) {
                const double t = l > 0.0 ? (want - acc) / l : 0.0;
                nx.push_back(x[i - 1] + (x[i] - x[i - 1]) * t);
                nz.push_back(z[i - 1] + (z[i] - z[i - 1]) * t);
                break;
            }
            acc += l;
        }
    }
    nx.push_back(x.back());
    nz.push_back(z.back());
    x.swap(nx);
    z.swap(nz);
}

// Catmull-Rom through the points, `sub` pieces per span.
void densify(std::vector<double>& x, std::vector<double>& z, int sub) {
    const std::size_t n = x.size();
    if (n < 3) return;
    std::vector<double> nx, nz;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const std::size_t i0 = i > 0 ? i - 1 : 0, i3 = std::min(i + 2, n - 1);
        for (int s = 0; s < sub; ++s) {
            const double t = static_cast<double>(s) / sub, t2 = t * t, t3 = t2 * t;
            auto cr = [&](const std::vector<double>& v) {
                return 0.5 * (2.0 * v[i] + (v[i + 1] - v[i0]) * t + (2.0 * v[i0] - 5.0 * v[i] + 4.0 * v[i + 1] - v[i3]) * t2 + (3.0 * v[i] - v[i0] - 3.0 * v[i + 1] + v[i3]) * t3);
            };
            nx.push_back(cr(x));
            nz.push_back(cr(z));
        }
    }
    nx.push_back(x.back());
    nz.push_back(z.back());
    x.swap(nx);
    z.swap(nz);
}

void finish(Route& r) {
    r.box = { 1e300, 1e300, -1e300, -1e300 };
    for (std::size_t i = 0; i < r.x.size(); ++i) {
        r.box[0] = std::min(r.box[0], r.x[i]);
        r.box[1] = std::min(r.box[1], r.z[i]);
        r.box[2] = std::max(r.box[2], r.x[i]);
        r.box[3] = std::max(r.box[3], r.z[i]);
    }
}

} // namespace

double Planet::near_x(double x, double ref) const {
    const double w = width_m();
    return x + std::round((ref - x) / w) * w;
}

int Planet::village_columns(const Params& p) const { return std::max(1, static_cast<int>(width_m() / p.human.village_spacing)); }

float Planet::site_suitability(double x, double z) const {
    const double u = wrap_x(x) / PIXEL_M - 0.5, v = std::clamp(z, 0.0, depth_m() - 1.0) / PIXEL_M - 0.5;
    const int ix = static_cast<int>(std::floor(u)), iz = static_cast<int>(std::floor(v));
    const float tx = static_cast<float>(u - ix), tz = static_cast<float>(v - iz);
    auto bil = [&](const std::vector<std::uint8_t>& f) {
        auto at = [&](int a, int b) { return static_cast<float>(f[pix(wrap_px(a), std::clamp(b, 0, H_ - 1))]); };
        return lerp(lerp(at(ix, iz), at(ix + 1, iz), tx), lerp(at(ix, iz + 1), at(ix + 1, iz + 1), tx), tz);
    };
    const float T = bil(tsea_) / 4.f - 30.f - 0.0065f * std::max(macro_height(x, z), 0.f);
    const float slope = amplitude(x, z) / 1500.f;
    const LocationGeo& g = locs_[location_at(x, z)];
    return farm_suitability(slope, T, bil(moist_) / 100.f, 0.f, farm_classes(g));
}

Place Planet::seat_place_locked(std::uint32_t loc, const Params& p, float era) const {
    const LocationGeo& g = locs_[loc];
    Place pl;
    pl.x = g.seat_x;
    pl.z = g.seat_z;
    pl.population = state_[loc].population * urban_share(state_[loc]);
    pl.location = loc;
    pl.seed = hash_u32(loc * 0x9e3779b9U ^ SALT_VILLAGE);
    pl.seat = true;
    pl.radius = settlement_radius(pl.population, p.human, era);
    return pl;
}

bool Planet::village_at_locked(int gi, int gj, const Params& p, float era, Place& out) const {
    const int cols = village_columns(p);
    const double cw = width_m() / cols, sp = p.human.village_spacing;
    const std::uint32_t h = hash2(gi, gj, SALT_VILLAGE);
    const double x = (gi + 0.15 + 0.7 * unit(h)) * cw;
    const double z = (gj + 0.15 + 0.7 * unit(rehash(h, 1))) * sp;
    if (z < 0.0 || z >= depth_m()) return false;
    const std::uint32_t owner = location_at(x, z);
    if (!geo_.is_land(owner) || !locs_[owner].has_seat) return false;
    const WorldState::Location& s = state_[owner];
    const LocationGeo& lg = locs_[owner];
    const float rural = s.population * (1.f - urban_share(s)) / std::max(lg.land_km2, 1.f);
    const float expected = rural * static_cast<float>(cw * sp * 1e-6) * site_suitability(x, z) / lg.suit_mean;
    const float chance = saturate(expected / p.human.people_per_village);
    if (unit(rehash(h, 2)) >= chance) return false;
    if (coast_distance(x, z, 256.0, p.coast_wander) < 120.f) return false;
    float wl, hgt;
    ground(x, z, 256.0, p, hgt, wl, nullptr);
    if (wl > hgt) return false;
    const Place seat = seat_place_locked(owner, p, era);
    double dx = std::fabs(x - seat.x);
    dx = std::min(dx, width_m() - dx);
    if (std::hypot(dx, z - seat.z) < seat.radius + 0.4 * sp) return false;
    out.x = x;
    out.z = z;
    out.population = std::max(expected, p.human.people_per_village) * (0.75f + 0.5f * unit(rehash(h, 3)));
    out.location = owner;
    out.seed = h;
    out.seat = false;
    out.radius = settlement_radius(out.population, p.human, era);
    return true;
}

void Planet::villages_in(double x0, double z0, double x1, double z1, const Params& p, std::vector<Place>& out) const {
    const int cols = village_columns(p);
    const double cw = width_m() / cols, sp = p.human.village_spacing;
    const int rows = static_cast<int>(depth_m() / sp) + 1;
    const int gx0 = static_cast<int>(std::floor(x0 / cw)), gx1 = static_cast<int>(std::floor(x1 / cw));
    const int gz0 = std::max(0, static_cast<int>(std::floor(z0 / sp))), gz1 = std::min(rows - 1, static_cast<int>(std::floor(z1 / sp)));
    const float era_now = era();
    std::shared_lock lock(state_mutex_);
    for (int gj = gz0; gj <= gz1; ++gj) {
        for (int gi = gx0; gi <= gx1; ++gi) {
            const int wi = ((gi % cols) + cols) % cols;
            Place v;
            if (!village_at_locked(wi, gj, p, era_now, v)) continue;
            v.x += (gi - wi) * cw;
            if (v.x < x0 || v.x >= x1 || v.z < z0 || v.z >= z1) continue;
            out.push_back(v);
        }
    }
}

void Planet::seats_in(double x0, double z0, double x1, double z1, std::vector<Place>& out) const {
    const Params p = params();
    const float era_now = era();
    const int bins_x = W_ / BIN_PX;
    const double bin_m = BIN_PX * PIXEL_M;
    const int bx0 = static_cast<int>(std::floor(x0 / bin_m)), bx1 = static_cast<int>(std::floor(x1 / bin_m));
    const int bz0 = std::max(0, static_cast<int>(std::floor(z0 / bin_m))), bz1 = std::min((H_ - 1) / BIN_PX, static_cast<int>(std::floor(z1 / bin_m)));
    std::shared_lock lock(state_mutex_);
    for (int bz = bz0; bz <= bz1; ++bz) {
        for (int bx = bx0; bx <= bx1; ++bx) {
            const int wb = ((bx % bins_x) + bins_x) % bins_x;
            const auto it = seat_bins_.find(static_cast<std::uint32_t>(bz) * 4096U + static_cast<std::uint32_t>(wb));
            if (it == seat_bins_.end()) continue;
            for (const std::uint32_t l : it->second) {
                Place s = seat_place_locked(l, p, era_now);
                s.x += (bx - wb) * bin_m;
                if (s.x < x0 || s.x >= x1 || s.z < z0 || s.z >= z1) continue;
                out.push_back(s);
            }
        }
    }
}

void Planet::locations_in(double x0, double z0, double x1, double z1, std::vector<std::uint32_t>& out) const {
    const int bins_x = W_ / BIN_PX;
    const double bin_m = BIN_PX * PIXEL_M;
    const int bx0 = static_cast<int>(std::floor(x0 / bin_m)), bx1 = std::min(bx0 + bins_x - 1, static_cast<int>(std::floor(x1 / bin_m)));
    const int bz0 = std::max(0, static_cast<int>(std::floor(z0 / bin_m))), bz1 = std::min((H_ - 1) / BIN_PX, static_cast<int>(std::floor(z1 / bin_m)));
    const std::size_t first = out.size();
    for (int bz = bz0; bz <= bz1; ++bz) {
        for (int bx = bx0; bx <= bx1; ++bx) {
            const int wb = ((bx % bins_x) + bins_x) % bins_x;
            const auto it = bound_bins_.find(static_cast<std::uint32_t>(bz) * 4096U + static_cast<std::uint32_t>(wb));
            if (it != bound_bins_.end()) out.insert(out.end(), it->second.begin(), it->second.end());
        }
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
    out.erase(std::unique(out.begin() + static_cast<std::ptrdiff_t>(first), out.end()), out.end());
}

float Planet::edge_townspeople_locked(int edge) const {
    const TrunkEdge& e = edges_[static_cast<std::size_t>(edge)];
    return std::min(state_[e.a].population * urban_share(state_[e.a]), state_[e.b].population * urban_share(state_[e.b]));
}

int Planet::edge_kind_locked(int edge, float era) const {
    return era >= 3.5f && edge_townspeople_locked(edge) >= 20000.f ? ROUTE_HIGHWAY : ROUTE_ROAD;
}

bool Planet::edge_rail_locked(int edge, float era, const Params& p) const {
    return era >= p.rail_era && edge_townspeople_locked(edge) >= p.rail_min_population;
}

std::shared_ptr<const Route> Planet::trunk_half(int edge, bool from_b, int kind) {
    const std::uint64_t key = (1ULL << 60) | (static_cast<std::uint64_t>(edge) << 8) | (from_b ? 16U : 0U) | static_cast<std::uint64_t>(kind);
    {
        std::lock_guard lock(route_mutex_);
        if (const auto* hit = routes_.get(key)) {
            stats_.route_hits.fetch_add(1);
            return *hit;
        }
    }
    const auto t0 = Clock::now();
    const Params p = params();
    const TrunkEdge& e = edges_[static_cast<std::size_t>(edge)];
    const std::uint32_t l = from_b ? e.b : e.a;
    const LocationGeo& g = locs_[l];
    const int goal = from_b ? e.pb : e.pa;
    const int start = static_cast<int>(pix(wrap_px(static_cast<int>(g.seat_x / PIXEL_M)), std::clamp(static_cast<int>(g.seat_z / PIXEL_M), 0, H_ - 1)));
    const bool rail = kind == ROUTE_RAIL;
    const float climb = rail ? 0.004f : 0.0015f; // pixel lengths per metre climbed: railways keep to gentler grades

    // A* over the location's own pixels, from the seat to its side of the border crossing
    auto hdist = [&](int a) {
        int dx = std::abs(a % W_ - goal % W_);
        dx = std::min(dx, W_ - dx);
        const int dy = std::abs(a / W_ - goal / W_);
        return static_cast<float>(std::max(dx, dy)) + 0.41421356f * static_cast<float>(std::min(dx, dy));
    };
    std::unordered_map<int, float> gs;
    std::unordered_map<int, int> came;
    using QE = std::pair<float, int>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
    gs[start] = 0.f;
    open.push({ hdist(start), start });
    bool found = false;
    while (!open.empty()) {
        const auto [f, cur] = open.top();
        open.pop();
        if (cur == goal) {
            found = true;
            break;
        }
        const float gc = gs[cur];
        if (f > gc + hdist(cur) + 1e-3f) continue;
        const int cx = cur % W_, cy = cur / W_;
        for (int k = 0; k < 8; ++k) {
            const int ny = cy + DY8[k];
            if (ny < 0 || ny >= H_) continue;
            const int n = static_cast<int>(pix(wrap_px(cx + DX8[k]), ny));
            if (n != goal && geo_.pixel_location[static_cast<std::size_t>(n)] != l) continue;
            const float len = (k & 1) ? 1.41421356f : 1.f;
            const float c = gc + len * (1.f + static_cast<float>(amp_[static_cast<std::size_t>(n)]) * 8.f / 600.f) + climb * std::fabs(dem_[static_cast<std::size_t>(n)] - dem_[static_cast<std::size_t>(cur)]);
            auto it = gs.find(n);
            if (it != gs.end() && it->second <= c) continue;
            gs[n] = c;
            came[n] = cur;
            open.push({ c + hdist(n), n });
        }
    }
    auto route = std::make_shared<Route>();
    route->kind = kind;
    if (found) {
        std::vector<int> path;
        for (int c = goal; c != start; c = came[c]) path.push_back(c);
        std::reverse(path.begin(), path.end());
        std::vector<double>& X = route->x;
        std::vector<double>& Z = route->z;
        X.push_back(g.seat_x);
        Z.push_back(g.seat_z);
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            const int q = path[i];
            const std::uint32_t h = hash_u32(static_cast<std::uint32_t>(q) ^ SALT_ROUTE);
            X.push_back(near_x((q % W_ + 0.25 + 0.5 * unit(h)) * PIXEL_M, X.back()));
            Z.push_back((q / W_ + 0.25 + 0.5 * unit(rehash(h, 1))) * PIXEL_M);
        }
        X.push_back(near_x(e.x, X.back()));
        Z.push_back(e.z);
        chaikin(X, Z);
        chaikin(X, Z);
        resample(X, Z, ROAD_STEP);

        // settle each point across the line onto even, dry ground, keeping the curve gentle
        const double min_wl = 256.0;
        const std::size_t n = X.size();
        std::vector<float> H(n), wet(n);
        auto height_cost = [&](double x, double z, float& h) {
            float wl;
            ground(x, z, min_wl, p, h, wl, nullptr);
            return wl > h ? 1e5f : 0.f;
        };
        for (std::size_t i = 0; i < n; ++i) wet[i] = height_cost(X[i], Z[i], H[i]);
        std::vector<std::uint8_t> moved(n, 1); // whether each point moved when it was last settled
        moved.front() = moved.back() = 0;
        const float grade = rail ? 6.f : 2.f;
        for (int it = 0; it < 3; ++it) {
            for (std::size_t i = 1; i + 1 < n; ++i) {
                if (!moved[i - 1] && !moved[i] && !moved[i + 1]) continue; // the same inputs settle it the same way
                const double tx = X[i + 1] - X[i - 1], tz = Z[i + 1] - Z[i - 1];
                const double tl = std::max(1e-6, std::hypot(tx, tz));
                const double nx = -tz / tl, nz = tx / tl;
                const double mx = 0.5 * (X[i - 1] + X[i + 1]), mz = 0.5 * (Z[i - 1] + Z[i + 1]);
                float best = std::numeric_limits<float>::max();
                double bx = X[i], bz = Z[i];
                float bh = H[i], bw = wet[i];
                for (int o = -2; o <= 2; ++o) {
                    const double cx = X[i] + nx * o * 120.0, cz = Z[i] + nz * o * 120.0;
                    float h = H[i];
                    const float w = o == 0 ? wet[i] : height_cost(cx, cz, h);
                    float c = w;
                    c += grade * (std::fabs(h - H[i - 1]) + std::fabs(H[i + 1] - h));
                    c += static_cast<float>(((cx - mx) * (cx - mx) + (cz - mz) * (cz - mz)) * 0.002);
                    if (c < best) {
                        best = c;
                        bx = cx;
                        bz = cz;
                        bh = h;
                        bw = w;
                    }
                }
                moved[i] = bx != X[i] || bz != Z[i];
                X[i] = bx;
                Z[i] = bz;
                H[i] = bh;
                wet[i] = bw;
            }
        }
        densify(X, Z, 4);
    }
    finish(*route);
    stats_.routes_refined.fetch_add(1);
    stats_.route_ms_x1000.fetch_add(static_cast<std::uint64_t>(ms_since(t0) * 1000.0));
    std::shared_ptr<const Route> made = route;
    std::lock_guard lock(route_mutex_);
    routes_.put(key, made, route_cache_capacity);
    return made;
}

void Planet::routes_in(double x0, double z0, double x1, double z1, std::vector<RouteRef>& out) {
    const Params p = params();
    const float era_now = era();
    auto keep = [&](const std::shared_ptr<const Route>& r, int last_level) {
        if (r->x.empty()) return;
        const double shift = near_x(r->box[0], x0) - r->box[0];
        if (r->box[0] + shift > x1 || r->box[2] + shift < x0 || r->box[1] > z1 || r->box[3] < z0) return;
        out.push_back({ r, shift, last_level });
    };
    std::vector<std::uint32_t> locs;
    locations_in(x0, z0, x1, z1, locs);
    struct Want {
        int edge;
        bool from_b;
        int kind;
        int last_level;
    };
    std::vector<Want> want;
    {
        std::shared_lock lock(state_mutex_);
        for (const std::uint32_t l : locs) {
            for (const int e : loc_edges_[l]) {
                const bool from_b = edges_[static_cast<std::size_t>(e)].b == l;
                const int last = last_symbol_level(edge_townspeople_locked(e), p.town_people);
                want.push_back({ e, from_b, edge_kind_locked(e, era_now), last });
                if (edge_rail_locked(e, era_now, p)) want.push_back({ e, from_b, ROUTE_RAIL, last });
            }
        }
    }
    for (const Want& w : want) keep(trunk_half(w.edge, w.from_b, w.kind), w.last_level);
}

}
