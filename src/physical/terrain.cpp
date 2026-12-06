#include "terrain.h"

#include "core/hash.h"
#include "core/noise.h"
#include "core/parallel.h"

#include <chrono>
#include <cmath>
#include <deque>
#include <queue>

namespace rota::physical {

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

constexpr int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
constexpr int DX4[4] = { 1, 0, -1, 0 };
constexpr int DY4[4] = { 0, 1, 0, -1 };

void blur_line(const float* in, float* out, int n, int stride, int r) {
    // running-sum box filter with clamped edges
    float sum = 0.f;
    for (int i = -r; i <= r; ++i) sum += in[std::clamp(i, 0, n - 1) * stride];
    const float inv = 1.f / static_cast<float>(2 * r + 1);
    for (int i = 0; i < n; ++i) {
        out[i * stride] = sum * inv;
        sum += in[std::min(i + r + 1, n - 1) * stride] - in[std::max(i - r, 0) * stride];
    }
}

// Chaikin corner cutting; keeps both endpoints.
void chaikin(std::vector<float>& x, std::vector<float>& z, std::vector<float>& f, int iterations) {
    for (int it = 0; it < iterations; ++it) {
        const std::size_t n = x.size();
        if (n < 3) return;
        std::vector<float> nx, nz, nf;
        nx.reserve(n * 2);
        nz.reserve(n * 2);
        nf.reserve(n * 2);
        nx.push_back(x[0]);
        nz.push_back(z[0]);
        nf.push_back(f[0]);
        for (std::size_t i = 0; i + 1 < n; ++i) {
            nx.push_back(0.75f * x[i] + 0.25f * x[i + 1]);
            nz.push_back(0.75f * z[i] + 0.25f * z[i + 1]);
            nf.push_back(0.75f * f[i] + 0.25f * f[i + 1]);
            nx.push_back(0.25f * x[i] + 0.75f * x[i + 1]);
            nz.push_back(0.25f * z[i] + 0.75f * z[i + 1]);
            nf.push_back(0.25f * f[i] + 0.75f * f[i + 1]);
        }
        nx.push_back(x[n - 1]);
        nz.push_back(z[n - 1]);
        nf.push_back(f[n - 1]);
        x.swap(nx);
        z.swap(nz);
        f.swap(nf);
    }
}

} // namespace

void box_blur(Grid<float>& g, int radius, int passes) {
    if (radius <= 0 || g.empty()) return;
    Grid<float> tmp;
    tmp.resize(g.w, g.h);
    for (int p = 0; p < passes; ++p) {
        parallel_rows(g.h, [&](int y) {
            blur_line(&g.v[static_cast<std::size_t>(y) * g.w], &tmp.v[static_cast<std::size_t>(y) * g.w], g.w, 1, radius);
        });
        parallel_ranges(g.w, [&](int b, int e) {
            for (int x = b; x < e; ++x) blur_line(&tmp.v[x], &g.v[x], g.h, g.w, radius);
        }, 16);
    }
}

float Terrain::slope_at(float x, float z) const {
    const float d = fine_spacing;
    const float hx = height_at(x + d, z) - height_at(x - d, z);
    const float hz = height_at(x, z + d) - height_at(x, z - d);
    return std::sqrt(hx * hx + hz * hz) / (2.f * d);
}

void Terrain::build(const TerrainParams& p) {
    auto t = Clock::now();
    smooth_lowlands(p);
    timings.smooth_ms = ms_since(t);
    t = Clock::now();
    find_water(p);
    timings.water_ms = ms_since(t);
    t = Clock::now();
    route(p);
    timings.routing_ms = ms_since(t);
    t = Clock::now();
    extract_rivers(p);
    timings.rivers_ms = ms_since(t);
    t = Clock::now();
    build_fine(p);
    set_river_levels(p);
    timings.fine_ms = ms_since(t);
}

void Terrain::smooth_lowlands(const TerrainParams& p) {
    prepared = source;
    // local relief: std dev over ~9 cells
    Grid<float> mean = prepared;
    Grid<float> sq;
    sq.resize(prepared.w, prepared.h);
    for (std::size_t i = 0; i < sq.size(); ++i) sq[i] = prepared[i] * prepared[i];
    box_blur(mean, 4, 2);
    box_blur(sq, 4, 2);
    relief.resize(prepared.w, prepared.h);
    for (std::size_t i = 0; i < sq.size(); ++i) relief[i] = std::sqrt(std::max(0.f, sq[i] - mean[i] * mean[i]));
    if (p.lowland_smoothing <= 0.f) return;
    for (int pass = 0; pass < 2; ++pass) {
        Grid<float> blurred = prepared;
        box_blur(blurred, 2, 2);
        for (std::size_t i = 0; i < prepared.size(); ++i) {
            if (prepared[i] <= p.sea_level) continue;
            const float w = p.lowland_smoothing * (1.f - noise::smoothstep(4.f, 30.f, relief[i]));
            prepared[i] = std::max(p.sea_level + 0.2f, noise::lerp(prepared[i], blurred[i], noise::saturate(w)));
        }
    }
}

constexpr float LAKE_TOLERANCE = 1.f; // metres: resampling speckles measured lake surfaces this much

void Terrain::find_water(const TerrainParams& p) {
    const int w = prepared.w;
    const int h = prepared.h;
    water_kind.resize(w, h, WATER_NONE);
    water_level.resize(w, h, p.sea_level);

    // Sea: cells at or below sea level connected to the edge or to clearly submarine ground.
    std::vector<int> stack;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float v = prepared.at(x, y);
            const bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1;
            if (v <= p.sea_level && (edge || v < p.sea_level - 3.f)) {
                water_kind.at(x, y) = WATER_SEA;
                stack.push_back(y * w + x);
            }
        }
    }
    while (!stack.empty()) {
        const int i = stack.back();
        stack.pop_back();
        const int x = i % w;
        const int y = i / w;
        for (int k = 0; k < 4; ++k) {
            const int nx = x + DX4[k];
            const int ny = y + DY4[k];
            if (!water_kind.inside(nx, ny) || water_kind.at(nx, ny) != WATER_NONE) continue;
            if (prepared.at(nx, ny) <= p.sea_level) {
                water_kind.at(nx, ny) = WATER_SEA;
                stack.push_back(ny * w + nx);
            }
        }
    }

    // Lakes: measured lakes are flat surfaces whose shores rise on every side. Each flat is grown
    // from its lowest cell, so a lake's speckled surface reads as one band [level, level + tol].
    std::vector<int> seeds;
    for (int y = 1; y < h - 1; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            if (water_kind.at(x, y) != WATER_NONE) continue;
            const float v = source.at(x, y);
            bool minimum = true;
            for (int k = 0; k < 4 && minimum; ++k) minimum = source.at(x + DX4[k], y + DY4[k]) >= v;
            if (minimum) seeds.push_back(y * w + x);
        }
    }
    std::sort(seeds.begin(), seeds.end(), [&](int a, int b) { return source[a] < source[b] || (source[a] == source[b] && a < b); });
    Grid<std::uint8_t> seeded;
    seeded.resize(w, h, 0);
    Grid<std::uint32_t> stamp;
    stamp.resize(w, h, 0);
    std::uint32_t pass_id = 0;
    const int min_cells = std::max(4, static_cast<int>(p.lake_min_area_km2 * 1e6f / (spacing * spacing)));
    std::vector<int> comp;
    for (int seed : seeds) {
        if (seeded[seed] || water_kind[seed] != WATER_NONE) continue;
        const float level = source[seed];
        ++pass_id;
        comp.clear();
        stack.clear();
        stack.push_back(seed);
        stamp[seed] = pass_id;
        int lower = 0;
        int border = 0;
        bool touches_edge = false;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            comp.push_back(i);
            if (source[i] == level) seeded[i] = 1;
            const int cx = i % w;
            const int cy = i / w;
            for (int k = 0; k < 4; ++k) {
                const int nx = cx + DX4[k];
                const int ny = cy + DY4[k];
                if (!stamp.inside(nx, ny)) {
                    touches_edge = true;
                    continue;
                }
                const int ni = ny * w + nx;
                if (stamp[ni] == pass_id) continue;
                const float nv = source[ni];
                if (nv >= level && nv <= level + LAKE_TOLERANCE && water_kind[ni] == WATER_NONE) {
                    stamp[ni] = pass_id;
                    stack.push_back(ni);
                } else {
                    stamp[ni] = pass_id;
                    ++border;
                    if (nv < level || water_kind[ni] != WATER_NONE) ++lower;
                }
            }
        }
        if (static_cast<int>(comp.size()) >= min_cells && !touches_edge && lower * 50 < border) {
            float top = level;
            for (int i : comp) top = std::max(top, source[i]);
            for (int i : comp) {
                water_kind[i] = WATER_LAKE;
                water_level[i] = top;
                prepared[i] = top - 2.f;
            }
        }
    }

    // Extend each water level a few cells onto land, so a bilinear lookup never blends a lake's
    // level with the sea's near its shore; the terrain height decides where water actually shows.
    for (int pass = 0; pass < 4; ++pass) {
        Grid<float> next = water_level;
        Grid<std::uint8_t> has;
        has.resize(w, h, 0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (water_kind.at(x, y) != WATER_NONE) continue;
                float best = -1e9f;
                for (int k = 0; k < 8; ++k) {
                    const int nx = x + DX8[k];
                    const int ny = y + DY8[k];
                    if (!water_kind.inside(nx, ny)) continue;
                    if (water_kind.at(nx, ny) == WATER_LAKE || (pass > 0 && water_level.at(nx, ny) != p.sea_level)) {
                        best = std::max(best, water_level.at(nx, ny));
                    }
                }
                if (best > -1e8f) next.at(x, y) = best;
            }
        }
        water_level = std::move(next);
    }
}

void Terrain::route(const TerrainParams& p) {
    const int w = prepared.w;
    const int h = prepared.h;
    const std::size_t n = prepared.size();

    // The surface water follows: measured heights plus a little noise on flats, so channels across
    // plains wander instead of running in grid-straight lines.
    Grid<float> r = prepared;
    if (p.stream_wander > 0.f) {
        parallel_rows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * w + x;
                if (water_kind[i] != WATER_NONE) continue;
                const float wx = (static_cast<float>(x) + 0.5f) * spacing;
                const float wz = (static_cast<float>(y) + 0.5f) * spacing;
                const float flat = 1.f - noise::smoothstep(3.f, 60.f, relief[i]);
                const float amp = p.stream_wander * (1.5f + 10.f * flat);
                r[i] += amp * noise::fbm(wx / 900.f, wz / 900.f, 3, p.seed ^ SALT_WANDER);
            }
        });
    }

    receiver.resize(w, h, -1);
    drainage_km2.resize(w, h, 0.f);
    std::vector<float> filled(n);
    std::vector<std::uint8_t> closed(n, 0);
    std::vector<int> order;
    order.reserve(n);

    struct Node {
        float h;
        int i;
        bool operator>(const Node& o) const { return h > o.h || (h == o.h && i > o.i); }
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    std::deque<int> pit;

    // Outlets: the sea's shore cells and the map edge.
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            if (water_kind[i] == WATER_SEA) {
                closed[i] = 1;
                filled[i] = p.sea_level;
                bool shore = false;
                for (int k = 0; k < 8; ++k) {
                    const int nx = x + DX8[k];
                    const int ny = y + DY8[k];
                    if (water_kind.inside(nx, ny) && water_kind.at(nx, ny) != WATER_SEA) shore = true;
                }
                if (shore) open.push({ p.sea_level, static_cast<int>(i) });
            } else if (x == 0 || y == 0 || x == w - 1 || y == h - 1) {
                closed[i] = 1;
                filled[i] = r[i];
                open.push({ r[i], static_cast<int>(i) });
            }
        }
    }

    while (!open.empty() || !pit.empty()) {
        int c;
        if (!pit.empty()) {
            c = pit.front();
            pit.pop_front();
        } else {
            c = open.top().i;
            open.pop();
        }
        if (water_kind[c] != WATER_SEA) order.push_back(c);
        const int cx = c % w;
        const int cy = c / w;
        for (int k = 0; k < 8; ++k) {
            const int nx = cx + DX8[k];
            const int ny = cy + DY8[k];
            if (!r.inside(nx, ny)) continue;
            const int ni = ny * w + nx;
            if (closed[ni]) continue;
            closed[ni] = 1;
            receiver[ni] = c;
            if (r[ni] <= filled[c]) {
                filled[ni] = std::nextafter(filled[c], 1e9f);
                pit.push_back(ni);
            } else {
                filled[ni] = r[ni];
                open.push({ r[ni], ni });
            }
        }
    }

    const float cell_km2 = spacing * spacing * 1e-6f;
    for (std::size_t i = 0; i < n; ++i) drainage_km2[i] = water_kind[i] == WATER_SEA ? 0.f : cell_km2;
    for (const Inflow& in : inflows) {
        // the lowest cell near the stated point, so the inflow lands in its valley
        const int ix = static_cast<int>(in.x / spacing);
        const int iz = static_cast<int>(in.z / spacing);
        const int rad = static_cast<int>(3000.f / spacing);
        int best = -1;
        for (int y = iz - rad; y <= iz + rad; ++y) {
            for (int x = ix - rad; x <= ix + rad; ++x) {
                if (!prepared.inside(x, y) || water_kind.at(x, y) == WATER_SEA) continue;
                if (best < 0 || prepared.at(x, y) < prepared[static_cast<std::size_t>(best)]) best = y * w + x;
            }
        }
        if (best >= 0) drainage_km2[static_cast<std::size_t>(best)] += in.area_km2;
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const int rc = receiver[static_cast<std::size_t>(*it)];
        if (rc >= 0 && water_kind[static_cast<std::size_t>(rc)] != WATER_SEA) {
            drainage_km2[static_cast<std::size_t>(rc)] += drainage_km2[static_cast<std::size_t>(*it)];
        }
    }
}

void Terrain::extract_rivers(const TerrainParams& p) {
    const int w = prepared.w;
    const std::size_t n = prepared.size();
    // stream threshold: 50 km2 at density 0 down to 0.05 km2 at density 1, log-spaced
    const float stream_km2 = std::pow(10.f, noise::lerp(std::log10(50.f), std::log10(0.05f), noise::saturate(p.stream_density)));
    auto channel = [&](std::size_t i) {
        return water_kind[i] == WATER_NONE && drainage_km2[i] >= stream_km2;
    };

    // For each channel cell, its largest upstream channel: that one continues the same river.
    std::vector<int> main_up(n, -1);
    std::vector<std::uint8_t> has_up(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!channel(i)) continue;
        const int rc = receiver[i];
        if (rc < 0) continue;
        has_up[static_cast<std::size_t>(rc)] = 1;
        const int cur = main_up[static_cast<std::size_t>(rc)];
        if (cur < 0 || drainage_km2[i] > drainage_km2[static_cast<std::size_t>(cur)]) main_up[static_cast<std::size_t>(rc)] = static_cast<int>(i);
    }

    rivers.clear();
    std::vector<int> river_of(n, -1);
    std::vector<std::pair<int, int>> pending_joins; // river index, cell it ends on
    for (std::size_t s = 0; s < n; ++s) {
        if (!channel(s) || has_up[s]) continue;
        River rv;
        std::vector<float> f;
        int c = static_cast<int>(s);
        const int idx = static_cast<int>(rivers.size());
        int end_cell = -1;
        while (true) {
            const std::size_t ci = static_cast<std::size_t>(c);
            rv.x.push_back((static_cast<float>(c % w) + 0.5f) * spacing);
            rv.z.push_back((static_cast<float>(c / w) + 0.5f) * spacing);
            f.push_back(drainage_km2[ci]);
            river_of[ci] = idx;
            const int rc = receiver[ci];
            if (rc < 0) break;
            const std::size_t ri = static_cast<std::size_t>(rc);
            if (water_kind[ri] != WATER_NONE || main_up[ri] != c) {
                // ends in the sea, a lake, or as a tributary joining at rc
                rv.x.push_back((static_cast<float>(rc % w) + 0.5f) * spacing);
                rv.z.push_back((static_cast<float>(rc / w) + 0.5f) * spacing);
                f.push_back(drainage_km2[ci]);
                if (water_kind[ri] == WATER_NONE) end_cell = rc;
                break;
            }
            c = rc;
        }
        chaikin(rv.x, rv.z, f, 2);
        rv.flow = f;
        rv.width.resize(f.size());
        for (std::size_t i = 0; i < f.size(); ++i) rv.width[i] = p.river_width_scale * 1.6f * std::pow(f[i], 0.42f);
        rv.visible = f.back() >= p.river_threshold_km2;
        if (end_cell >= 0) pending_joins.emplace_back(idx, end_cell);
        rivers.push_back(std::move(rv));
    }
    for (auto [ri, cell] : pending_joins) rivers[static_cast<std::size_t>(ri)].joins = river_of[static_cast<std::size_t>(cell)];
}

void Terrain::build_fine(const TerrainParams& p) {
    factor = std::clamp(p.upsample, 1, 4);
    fine_spacing = spacing / static_cast<float>(factor);
    const int fw = prepared.w * factor;
    const int fh = prepared.h * factor;
    height.resize(fw, fh);
    Grid<float> upsampled;
    upsampled.resize(fw, fh);
    const float inv = 1.f / static_cast<float>(factor);

    // sea and lake masks at fine resolution
    Grid<float> sea_frac;
    sea_frac.resize(prepared.w, prepared.h);
    for (std::size_t i = 0; i < sea_frac.size(); ++i) sea_frac[i] = water_kind[i] == WATER_SEA ? 1.f : 0.f;

    const float rmax = 400.f;
    parallel_rows(fh, [&](int y) {
        for (int x = 0; x < fw; ++x) {
            const float bx = (static_cast<float>(x) + 0.5f) * inv - 0.5f;
            const float by = (static_cast<float>(y) + 0.5f) * inv - 0.5f;
            const float base = prepared.bicubic(bx, by);
            upsampled.at(x, y) = base;
            float v = base;
            const float rel = relief.bilinear(bx, by);
            if (p.detail_amount > 0.f && base > p.sea_level) {
                const float wx = (static_cast<float>(x) + 0.5f) * fine_spacing;
                const float wz = (static_cast<float>(y) + 0.5f) * fine_spacing;
                const float amp = p.detail_amount * std::min(rel, rmax) * noise::smoothstep(2.f, 40.f, rel);
                const float rg = noise::ridged(wx / p.detail_wavelength, wz / p.detail_wavelength, 4, p.seed ^ SALT_TERRAIN, p.ridge_sharpness);
                const float fb = noise::fbm(wx / (p.detail_wavelength * 0.35f), wz / (p.detail_wavelength * 0.35f), 3, p.seed ^ (SALT_TERRAIN + 7));
                v += amp * (1.6f * (rg - 0.45f) + 0.35f * fb);
            }
            height.at(x, y) = v;
        }
    });

    // Carve every channel: each segment cuts a smooth U across its valley width, deepest under the
    // largest rivers (log-scaled, so small streams still notch the slopes).
    auto t = Clock::now();
    float max_flow = 1.f;
    for (const River& rv : rivers) max_flow = std::max(max_flow, rv.flow.back());
    const float min_flow = std::pow(10.f, noise::lerp(std::log10(50.f), std::log10(0.05f), noise::saturate(p.stream_density)));
    struct Seg {
        float ax, az, bx, bz, depth, half;
    };
    std::vector<Seg> segs;
    for (const River& rv : rivers) {
        for (std::size_t i = 0; i + 1 < rv.x.size(); ++i) {
            const float f = rv.flow[i];
            const float rel = std::log(f / min_flow + 1.f) / std::log(max_flow / min_flow + 1.f);
            const float depth = p.carve_depth * rel;
            const float half = 0.5f * p.valley_width * std::pow(f / max_flow, p.wider_downstream) + 0.5f * rv.width[i] + fine_spacing;
            segs.push_back({ rv.x[i], rv.z[i], rv.x[i + 1], rv.z[i + 1], depth, std::max(half, fine_spacing * 1.5f) });
        }
    }
    constexpr int TILE = 32;
    const int tw = (fw + TILE - 1) / TILE;
    const int th = (fh + TILE - 1) / TILE;
    std::vector<std::vector<int>> bins(static_cast<std::size_t>(tw) * th);
    for (std::size_t s = 0; s < segs.size(); ++s) {
        const Seg& g = segs[s];
        const float x0 = std::min(g.ax, g.bx) - g.half;
        const float x1 = std::max(g.ax, g.bx) + g.half;
        const float z0 = std::min(g.az, g.bz) - g.half;
        const float z1 = std::max(g.az, g.bz) + g.half;
        const int tx0 = std::clamp(static_cast<int>(x0 / fine_spacing) / TILE, 0, tw - 1);
        const int tx1 = std::clamp(static_cast<int>(x1 / fine_spacing) / TILE, 0, tw - 1);
        const int tz0 = std::clamp(static_cast<int>(z0 / fine_spacing) / TILE, 0, th - 1);
        const int tz1 = std::clamp(static_cast<int>(z1 / fine_spacing) / TILE, 0, th - 1);
        for (int tz = tz0; tz <= tz1; ++tz)
            for (int tx = tx0; tx <= tx1; ++tx) bins[static_cast<std::size_t>(tz) * tw + tx].push_back(static_cast<int>(s));
    }
    Grid<float> influence;
    influence.resize(fw, fh, 0.f);
    parallel_ranges(tw * th, [&](int b, int e) {
        for (int ti = b; ti < e; ++ti) {
            const auto& bin = bins[static_cast<std::size_t>(ti)];
            if (bin.empty()) continue;
            const int tx = ti % tw;
            const int tz = ti / tw;
            for (int y = tz * TILE; y < std::min(fh, (tz + 1) * TILE); ++y) {
                for (int x = tx * TILE; x < std::min(fw, (tx + 1) * TILE); ++x) {
                    const float px = (static_cast<float>(x) + 0.5f) * fine_spacing;
                    const float pz = (static_cast<float>(y) + 0.5f) * fine_spacing;
                    float cut = 0.f;
                    float infl = 0.f;
                    for (int si : bin) {
                        const Seg& g = segs[static_cast<std::size_t>(si)];
                        const float vx = g.bx - g.ax;
                        const float vz = g.bz - g.az;
                        const float len2 = vx * vx + vz * vz;
                        float tt = len2 > 0.f ? ((px - g.ax) * vx + (pz - g.az) * vz) / len2 : 0.f;
                        tt = std::clamp(tt, 0.f, 1.f);
                        const float dx = px - (g.ax + vx * tt);
                        const float dz = pz - (g.az + vz * tt);
                        const float d = std::sqrt(dx * dx + dz * dz) / g.half;
                        if (d >= 1.f) continue;
                        const float prof = (1.f - d * d) * (1.f - d * d);
                        cut = std::max(cut, g.depth * prof);
                        infl = std::max(infl, prof);
                    }
                    height.at(x, y) -= cut;
                    influence.at(x, y) = infl;
                }
            }
        }
    }, 4);
    timings.carve_ms = ms_since(t);

    if (p.divide_mass > 0.f) {
        parallel_rows(fh, [&](int y) {
            for (int x = 0; x < fw; ++x) {
                const float rel = relief.bilinear((static_cast<float>(x) + 0.5f) * inv - 0.5f, (static_cast<float>(y) + 0.5f) * inv - 0.5f);
                height.at(x, y) += p.divide_mass * (1.f - influence.at(x, y)) * noise::smoothstep(5.f, 150.f, rel);
            }
        });
    }

    if (p.keep_measured > 0.f && factor > 1) {
        Grid<float> residual;
        residual.resize(fw, fh);
        for (std::size_t i = 0; i < residual.size(); ++i) residual[i] = height[i] - upsampled[i];
        box_blur(residual, factor * 2, 2);
        for (std::size_t i = 0; i < residual.size(); ++i) height[i] -= p.keep_measured * residual[i];
    }

    if (p.terrace_step > 0.f) {
        const float s = p.terrace_step;
        const float e0 = 1.f - 0.95f * noise::saturate(p.terrace_sharpness);
        for (std::size_t i = 0; i < height.size(); ++i) {
            if (height[i] <= p.sea_level) continue;
            const float q = height[i] / s;
            const float fl = std::floor(q);
            const float stepped = (fl + noise::smoothstep(e0, 1.f, q - fl)) * s;
            height[i] = noise::lerp(height[i], stepped, 0.85f);
        }
    }

    // Water decides the shoreline: only the measured sea may dip below sea level, and lakes keep a bed
    // below their surface.
    parallel_rows(fh, [&](int y) {
        for (int x = 0; x < fw; ++x) {
            const float bx = (static_cast<float>(x) + 0.5f) * inv - 0.5f;
            const float by = (static_cast<float>(y) + 0.5f) * inv - 0.5f;
            const float sea = sea_frac.bilinear(bx, by);
            float& v = height.at(x, y);
            if (sea < 0.02f) v = std::max(v, p.sea_level + 0.25f);
            else if (sea > 0.98f) v = std::min(v, p.sea_level - 0.5f);
            const int cx = std::clamp(static_cast<int>(bx + 0.5f), 0, prepared.w - 1);
            const int cy = std::clamp(static_cast<int>(by + 0.5f), 0, prepared.h - 1);
            if (water_kind.at(cx, cy) == WATER_LAKE) v = std::min(v, water_level.at(cx, cy) - 1.5f);
        }
    });
}

void Terrain::set_river_levels(const TerrainParams& p) {
    // Water surface along each river: the carved ground under it, never rising downstream; then the
    // ground under the water is cut below that surface so the water never floats over a bank.
    std::vector<int> order(rivers.size());
    for (std::size_t i = 0; i < rivers.size(); ++i) order[i] = static_cast<int>(i);
    for (River& rv : rivers) {
        rv.level.resize(rv.x.size());
        float running = 1e9f;
        for (std::size_t i = 0; i < rv.x.size(); ++i) {
            running = std::min(running, height_at(rv.x[i], rv.z[i]) + 0.2f);
            rv.level[i] = std::max(running, p.sea_level);
        }
    }
    for (const River& rv : rivers) {
        if (!rv.visible) continue;
        for (std::size_t i = 0; i < rv.x.size(); ++i) {
            const float half = 0.5f * rv.width[i] + fine_spacing;
            const int r = static_cast<int>(std::ceil(half / fine_spacing));
            const int cx = static_cast<int>(rv.x[i] / fine_spacing);
            const int cz = static_cast<int>(rv.z[i] / fine_spacing);
            for (int y = cz - r; y <= cz + r; ++y) {
                for (int x = cx - r; x <= cx + r; ++x) {
                    if (!height.inside(x, y)) continue;
                    const float dx = (static_cast<float>(x) + 0.5f) * fine_spacing - rv.x[i];
                    const float dz = (static_cast<float>(y) + 0.5f) * fine_spacing - rv.z[i];
                    if (dx * dx + dz * dz > half * half) continue;
                    float& v = height.at(x, y);
                    v = std::min(v, rv.level[i] - 0.6f);
                }
            }
        }
    }
}

Grid<float> generate_continent(const ProceduralParams& p) {
    Grid<float> g;
    g.resize(p.width, p.height);
    const float W = static_cast<float>(p.width) * p.spacing;
    const float H = static_cast<float>(p.height) * p.spacing;
    const float scale = std::min(W, H);
    parallel_rows(p.height, [&](int y) {
        for (int x = 0; x < p.width; ++x) {
            const float wx = (static_cast<float>(x) + 0.5f) * p.spacing;
            const float wz = (static_cast<float>(y) + 0.5f) * p.spacing;
            const float u = wx / scale;
            const float v = wz / scale;
            // warped continental shape with an edge falloff so the land sits inside the map
            const float qx = u + 0.35f * noise::fbm(u * 2.f, v * 2.f, 3, p.seed + 11);
            const float qz = v + 0.35f * noise::fbm(u * 2.f + 5.2f, v * 2.f + 1.3f, 3, p.seed + 12);
            float c = noise::fbm(qx * 2.2f, qz * 2.2f, 5, p.seed + 13);
            const float ex = std::min(wx, W - wx) / scale;
            const float ez = std::min(wz, H - wz) / scale;
            c += 0.9f * (noise::smoothstep(0.f, 0.22f, std::min(ex, ez)) - 1.f);
            c += (p.land_fraction - 0.5f) * 0.6f;
            if (c < 0.f) {
                // shelf then slope to the deep
                const float d = -c;
                g.at(x, y) = -(30.f * noise::smoothstep(0.f, 0.05f, d) + 2500.f * noise::smoothstep(0.06f, 0.35f, d)) - 2.f;
                continue;
            }
            const float land = noise::smoothstep(0.f, 0.08f, c);
            // mountain ranges along the zero-crossings of a low-frequency field
            const float rangef = 1.f - std::fabs(noise::fbm(qx * p.range_count * 0.9f + 3.1f, qz * p.range_count * 0.9f, 3, p.seed + 21));
            const float range = noise::smoothstep(0.55f, 0.92f, rangef) * noise::smoothstep(0.03f, 0.25f, c);
            const float peaks = noise::ridged(wx / 9000.f, wz / 9000.f, 6, p.seed + 31, 0.6f);
            const float hills = 0.5f + 0.5f * noise::fbm(wx / 14000.f, wz / 14000.f, 5, p.seed + 41);
            float hgt = 2.f + c * 180.f + land * p.hill_height * hills * hills;
            hgt += range * p.mountain_height * (0.35f + 0.65f * peaks);
            g.at(x, y) = hgt;
        }
    });
    return g;
}

}
