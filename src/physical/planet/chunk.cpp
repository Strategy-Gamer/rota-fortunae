#include "planet.h"

#include "../core/hash.h"
#include "../core/noise.h"
#include "../meshgen.h"
#include "../network.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace rota::physical::planet {

using noise::lerp;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr float SYMBOL_POPULATION = 12.f;  // people a place needs per 2^level to keep its buildings
constexpr double TOWN_REACH = 6000.0;      // the farthest a town's buildings stand from its centre
constexpr int TRUE_LEVEL = 4;              // places keep their true size up to this symbol level; rf_object.gdshaderinc matches
constexpr float ANCHOR_M = 24.f;           // unit of a building's packed offset from its place; rf_object.gdshaderinc matches
constexpr double ROUTE_MARGIN = 400.0;     // roads this near a chunk may bridge water in it
constexpr int ROUTE_STREET_KIND = 5;       // ribbon kinds 5..7: town streets by level; ribbon.gdshader matches

// The ground as the view draws it at one page level: what objects stand on, so they sit on the terrain.
class PageGround final : public ScatterGround {
public:
    PageGround(Planet& planet, int level) : P(planet), level_(level), t_(texel_size(level)), ps_(page_size(level)) {}

    bool inside(double, double z) const override { return z >= 0.0 && z < P.depth_m(); }
    GroundSample sample(double x, double z) const override {
        Tap q = tap(x, z);
        auto ch = [&](const std::vector<std::uint8_t>& v, int c) {
            auto at = [&](std::size_t o) { return static_cast<float>(v[o * 4 + static_cast<std::size_t>(c)]); };
            return lerp(lerp(at(q.o00), at(q.o10), q.tx), lerp(at(q.o01), at(q.o11), q.tx), q.tz) / 255.f;
        };
        const PageData& d = *q.page;
        return { ch(d.a, 3), ch(d.b, 0) * 60.f - 25.f, ch(d.b, 1) * 2.f, ch(d.b, 3) };
    }
    float height(double x, double z) const override { return hw(x, z, 0); }
    float water_level(double x, double z) const { return hw(x, z, 1); }
    bool water(double x, double z) const override { return hw(x, z, 0) < hw(x, z, 1) + 0.3f; }

private:
    struct Tap {
        const PageData* page;
        std::size_t o00, o10, o01, o11;
        float tx, tz;
    };
    Planet& P;
    int level_;
    double t_, ps_;
    mutable std::vector<std::pair<std::uint64_t, std::shared_ptr<const PageData>>> recent_;

    const PageData& page_at(double x, double z, double& lx, double& lz) const {
        const int pxs = P.pages_x(level_);
        int px = static_cast<int>(std::floor(x / ps_));
        lx = x - px * ps_;
        px = ((px % pxs) + pxs) % pxs;
        const int pz = std::clamp(static_cast<int>(std::floor(z / ps_)), 0, P.pages_z(level_) - 1);
        lz = std::clamp(z - pz * ps_, 0.0, ps_ - 1e-6);
        const std::uint64_t key = (static_cast<std::uint64_t>(px) << 32) | static_cast<std::uint32_t>(pz);
        for (const auto& [k, pd] : recent_)
            if (k == key) return *pd;
        recent_.emplace_back(key, P.page(level_, px, pz));
        return *recent_.back().second;
    }
    Tap tap(double x, double z) const {
        double lx, lz;
        Tap q;
        q.page = &page_at(x, z, lx, lz);
        // data texel j is centred (j + 0.5) texels in; page index i = j + 1 past the gutter
        const double u = lx / t_ + 0.5, v = lz / t_ + 0.5;
        const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
        q.tx = static_cast<float>(u - i);
        q.tz = static_cast<float>(v - j);
        q.o00 = static_cast<std::size_t>(j * PAGE_SIDE + i);
        q.o10 = q.o00 + 1;
        q.o01 = q.o00 + PAGE_SIDE;
        q.o11 = q.o01 + 1;
        return q;
    }
    float hw(double x, double z, int c) const {
        Tap q = tap(x, z);
        auto at = [&](std::size_t o) { return q.page->hw[o * 2 + static_cast<std::size_t>(c)]; };
        return lerp(lerp(at(q.o00), at(q.o10), q.tx), lerp(at(q.o01), at(q.o11), q.tx), q.tz);
    }
};

// Past TRUE_LEVEL a place is drawn as it is there, magnified so it keeps its size on screen.
double magnification(int k) { return k > TRUE_LEVEL ? static_cast<double>(1 << (k - TRUE_LEVEL)) : 1.0; }

// Where the symbol scale goes: a place's building past TRUE_LEVEL, as its level and its offset from the
// point the place grows from in the place's own metres, negated so rf_object.gdshaderinc can tell.
float pack_anchor(int k, float dx, float dz) {
    auto q = [](float v) { return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(v / ANCHOR_M)) + 512, 0, 1023)); };
    return -static_cast<float>(static_cast<std::uint32_t>(k) | (q(dx) << 4) | (q(dz) << 14));
}

std::shared_ptr<const Town> symbol_town(const Place& pl, float era) {
    auto t = std::make_shared<Town>();
    t->buildings.push_back({ 0.f, 0.f, unit(rehash(pl.seed, 1)) * 3.14159265f, 11.f, 19.f, era < 0.7f ? B_TEMPLE : B_CHURCH, 0, pl.seed, 0.4f });
    return t;
}

struct Candidate {
    std::int64_t cell;
    float score;
    std::uint32_t hash;
    const Building* b;
    std::size_t town;
};

} // namespace

std::vector<std::vector<float>> Planet::build_chunk(int k, int cx, int cz, int* count_out) {
    const auto t0 = Clock::now();
    std::vector<std::vector<float>> out(A_COUNT);
    int count = 0;
    k = std::clamp(k, 0, MAX_SYMBOL_LEVEL);
    const double C = chunk_size(k);
    cx = ((cx % chunks_x(k)) + chunks_x(k)) % chunks_x(k);
    const double x0 = cx * C, z0 = cz * C, x1 = x0 + C, z1 = z0 + C;
    if (z0 >= depth_m() || cz < 0) {
        if (count_out) *count_out = 0;
        return out;
    }
    const Params p = params();
    const float era_now = era();
    PageGround g(*this, page_level_for_symbol(k));

    ScatterContext sc;
    sc.level = k;
    sc.x0 = x0;
    sc.z0 = z0;
    sc.size = static_cast<float>(C);
    sc.origin_x = x0;
    sc.origin_z = z0;
    sc.p = p.scatter;
    sc.era = era_now;
    sc.mediterranean = locs_[location_at(x0 + C * 0.5, z0 + C * 0.5)].koppen == K_MEDITERRANEAN;

    // places whose buildings can reach the chunk, nearest first by seed for a stable order; villages
    // only while they are drawn true to size
    const int kt = std::min(k, TRUE_LEVEL);
    const double mag = magnification(k);
    const double reach = TOWN_REACH * (2.0 * mag - 1.0);  // a magnified place grows from a point up to its own reach off centre
    const float min_pop = SYMBOL_POPULATION * static_cast<float>(1 << kt);
    std::vector<Place> places;
    seats_in(x0 - reach, z0 - reach, x1 + reach, z1 + reach, places);
    if (k <= TRUE_LEVEL) villages_in(x0 - reach, z0 - reach, x1 + reach, z1 + reach, p, places);
    const double cell = p.human.house_spacing * 1.1 * (1 << kt);  // in the place's own metres
    // the point a magnified place grows from, off its centre: on the shore for a place against the sea,
    // so it spreads along the coast and inland instead of over the water
    auto anchor_of = [&](const Place& pl) -> std::array<double, 2> {
        constexpr double H = 64.0;
        const auto cd = [&](double x, double z) { return static_cast<double>(coast_distance(x, z, 256.0, p.coast_wander)); };
        const double d = cd(pl.x, pl.z);
        if (mag == 1.0 || d >= pl.radius) return { 0.0, 0.0 };
        const double gx = (cd(pl.x + H, pl.z) - cd(pl.x - H, pl.z)) / (2.0 * H), gz = (cd(pl.x, pl.z + H) - cd(pl.x, pl.z - H)) / (2.0 * H);
        const double g2 = gx * gx + gz * gz;
        return g2 > 1e-4 ? std::array<double, 2>{ -d * gx / g2, -d * gz / g2 } : std::array<double, 2>{ 0.0, 0.0 };
    };
    struct Shown {
        Place pl;
        std::shared_ptr<const Town> t;
        std::array<double, 2> anchor;
    };
    std::vector<Shown> towns;
    for (const Place& pl : places) {
        if (pl.population < min_pop) continue;
        const double r = (pl.radius * 1.6 + 300.0) * (2.0 * mag - 1.0);
        if (pl.x + r < x0 || pl.x - r > x1 || pl.z + r < z0 || pl.z - r > z1) continue;
        // a town no wider than a symbol cell shows as its one most important building, so it needs no layout
        const bool symbol = k > 0 && cell >= 2.0 * pl.radius;
        towns.push_back({ pl, symbol ? symbol_town(pl, era_now) : town(pl), anchor_of(pl) });
    }

    std::vector<RouteRef> routes;
    if (k <= 3) routes_in(x0 - ROUTE_MARGIN, z0 - ROUTE_MARGIN, x1 + ROUTE_MARGIN, z1 + ROUTE_MARGIN, k <= 1, routes);

    scatter_nature(sc, g, out, count);

    // buildings: every one at level 0, one representative per cell of its place above it, as on a map
    std::vector<Candidate> cands;
    for (std::size_t ti = 0; ti < towns.size(); ++ti) {
        for (const Building& b : towns[ti].t->buildings) {
            if (k > 0 && (b.kind == B_WALL || b.kind == B_PIER || b.kind == B_CRANE)) continue;
            const auto ci = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(b.x / cell))) & 0xffffU;
            const auto cj = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(b.z / cell))) & 0xffffU;
            const std::int64_t key = k == 0 ? 0 : static_cast<std::int64_t>((static_cast<std::uint64_t>(ti) << 32) | (ci << 16) | cj);
            cands.push_back({ key, static_cast<float>(building_importance(b.kind)) + unit(b.hash) * 2.5f, b.hash, &b, ti });
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        if (a.cell != b.cell) return a.cell < b.cell;
        if (a.score != b.score) return a.score > b.score;
        return a.hash < b.hash;
    });
    for (std::size_t i = 0; i < cands.size(); ++i) {
        const Candidate& c = cands[i];
        if (k > 0 && i > 0 && cands[i - 1].cell == c.cell) continue;
        const Building& b = *c.b;
        const Shown& S = towns[c.town];
        const double ox = b.x - S.anchor[0], oz = b.z - S.anchor[1];
        const double bx = S.pl.x + S.anchor[0] + ox * mag, bz = S.pl.z + S.anchor[1] + oz * mag;
        if (bx < x0 || bx >= x1 || bz < z0 || bz >= z1) continue;
        // a magnified place spreads over ground its own layout never saw
        if (mag > 1.0 && g.water(bx, bz)) continue;
        const float anchor = k >= TRUE_LEVEL ? pack_anchor(k, static_cast<float>(ox), static_cast<float>(oz)) : 0.f;
        emit_building(sc, g, bx, bz, b.angle, b.width, b.depth, b.kind, b.hash, b.lit, b.kind == B_PIER ? g.water_level(bx, bz) : 0.f, out, count, anchor);
    }

    // bridges where a road meets visible water
    if (k <= 3) {
        const double step = 4.0 * (1 << k);
        for (const RouteRef& rr : routes) {
            const Route& r = *rr.route;
            bool wet = false;
            double sx = 0.0, sz = 0.0, lx = 0.0, lz = 0.0;
            for (std::size_t i = 0; i + 1 < r.x.size(); ++i) {
                const double ax = r.x[i] + rr.shift, az = r.z[i], bx = r.x[i + 1] + rr.shift, bz = r.z[i + 1];
                if (std::max(ax, bx) < x0 - ROUTE_MARGIN || std::min(ax, bx) > x1 + ROUTE_MARGIN || std::max(az, bz) < z0 - ROUTE_MARGIN || std::min(az, bz) > z1 + ROUTE_MARGIN) continue;
                const int n = std::max(1, static_cast<int>(std::hypot(bx - ax, bz - az) / step));
                for (int q = 0; q < n; ++q) {
                    const double x = ax + (bx - ax) * q / n, z = az + (bz - az) * q / n;
                    const bool w = g.inside(x, z) && g.water(x, z);
                    if (w && !wet) {
                        sx = x;
                        sz = z;
                    }
                    if (w) {
                        lx = x;
                        lz = z;
                    }
                    if (!w && wet) {
                        const double mx = 0.5 * (sx + lx), mz = 0.5 * (sz + lz);
                        const double len = std::hypot(lx - sx, lz - sz) + 2.0 * step + 6.0;
                        if (mx >= x0 && mx < x1 && mz >= z0 && mz < z1 && len < 1500.0) {
                            const float scale = static_cast<float>(1 << k);
                            const float y = std::max(g.height(mx, mz), g.water_level(mx, mz)) + 1.f;
                            const bool rail = r.kind == ROUTE_RAIL;
                            const Rgb material = era_now >= 3.f && rail ? Rgb{ 0.36f, 0.36f, 0.4f } : Rgb{ 0.78f, 0.72f, 0.62f };
                            push_instance(out[rail ? A_BRIDGE_RAIL : A_BRIDGE_ROAD], static_cast<float>(mx - x0), y, static_cast<float>(mz - z0),
                                static_cast<float>(std::atan2(lz - sz, lx - sx)), static_cast<float>(len), 6.f * std::max(1.f, scale * 0.5f),
                                (rail ? 7.f : 8.f) * std::max(1.f, scale * 0.5f), 0, 0.f, scale, material, 0.f);
                            ++count;
                        }
                    }
                    wet = w;
                }
            }
        }
    }

    if (count_out) *count_out = count;
    stats_.chunks_built.fetch_add(1);
    stats_.chunk_ms_x1000.fetch_add(static_cast<std::uint64_t>(ms_since(t0) * 1000.0));
    return out;
}

// A chunk reads the pages under it (to a texel past its edge), the towns whose buildings can reach
// it and, close in, the roads and tracks beside it. Places stand within BORDER_WANDER of their pixels.
double Planet::chunk_reach(int k) const {
    const int pl = page_level_for_symbol(k);
    const double pages = page_reach(pl) + std::max(0.0, page_size(pl) - chunk_size(k)) + texel_size(pl);
    const double roads = BORDER_WANDER + ROUTE_MARGIN + (k <= 1 ? link_reach(params()) : 0.0);
    return std::max({ pages, BORDER_WANDER + TOWN_REACH * (2.0 * magnification(k) - 1.0), roads });
}

// A ribbon tile draws the roads and tracks through it and the streets of towns that reach it.
double Planet::ribbon_reach() const { return BORDER_WANDER + std::max(TOWN_REACH, link_reach(params())); }

Ribbon Planet::ribbon_tile(int what, int band, int tx, int tz) {
    const auto t0 = Clock::now();
    Ribbon rb;
    const double T = ribbon_tile_size(band);
    const int tiles = static_cast<int>(width_m() / T + 0.5);
    tx = ((tx % tiles) + tiles) % tiles;
    const double x0 = tx * T, z0 = tz * T, x1 = x0 + T, z1 = z0 + T;
    std::vector<float> xs, zs, ls, ws;
    auto in_tile = [&](double x, double z) { return x >= x0 && x < x1 && z >= z0 && z < z1; };
    // a polyline's segments belong to the tile holding their first point, so neighbours never overlap
    auto flush = [&](float width, int kind, float importance, bool levels) {
        if (xs.size() >= 2) rb.emit(xs, zs, levels ? &ls : nullptr, levels ? &ws : nullptr, width, kind, importance);
        xs.clear();
        zs.clear();
        ls.clear();
        ws.clear();
    };
    const std::size_t stride = static_cast<std::size_t>(1) << std::min(band * 2, 6);

    if (what == 0) {
        const float min_km2 = RIVER_KM2 * std::sqrt(static_cast<float>(1 << band)); // coarse tiles keep only the larger rivers
        const int px0 = static_cast<int>(std::floor(x0 / PIXEL_M)) - 1, px1 = static_cast<int>(std::floor(x1 / PIXEL_M)) + 1;
        const int pz0 = std::max(0, static_cast<int>(std::floor(z0 / PIXEL_M)) - 1), pz1 = std::min(H_ - 1, static_cast<int>(std::floor(z1 / PIXEL_M)) + 1);
        for (int py = pz0; py <= pz1; ++py) {
            for (int pxu = px0; pxu <= px1; ++pxu) {
                const auto it = river_at_.find(static_cast<std::uint32_t>(pix(wrap_px(pxu), py)));
                if (it == river_at_.end()) continue;
                const RiverNode& nd = rivers_[static_cast<std::size_t>(it->second)];
                if (nd.km2 < min_km2) continue;
                const auto line = river_line(it->second);
                const double bx = near_x(nd.x, x0 + T * 0.5);
                const std::size_t n = line->dx.size();
                for (std::size_t i = 0; i < n; i += stride) {
                    const std::size_t j = std::min(i + stride, n - 1);
                    const double ax = bx + line->dx[i], az = nd.z + line->dz[i];
                    if (!in_tile(ax, az) || j == i) {
                        flush(0.f, 0, nd.km2, true);
                        continue;
                    }
                    if (xs.empty()) {
                        xs.push_back(static_cast<float>(ax - x0));
                        zs.push_back(static_cast<float>(az - z0));
                        ls.push_back(line->level[i]);
                        ws.push_back(line->width[i]);
                    }
                    xs.push_back(static_cast<float>(bx + line->dx[j] - x0));
                    zs.push_back(static_cast<float>(nd.z + line->dz[j] - z0));
                    ls.push_back(line->level[j]);
                    ws.push_back(line->width[j]);
                }
                flush(0.f, 0, nd.km2, true);
            }
        }
    } else if (what == 3) {
        std::vector<Place> places;
        seats_in(x0 - TOWN_REACH, z0 - TOWN_REACH, x1 + TOWN_REACH, z1 + TOWN_REACH, places);
        villages_in(x0 - TOWN_REACH, z0 - TOWN_REACH, x1 + TOWN_REACH, z1 + TOWN_REACH, params(), places);
        for (const Place& pl : places) {
            const double r = pl.radius * 1.6 + 300.0;
            if (pl.x + r < x0 || pl.x - r > x1 || pl.z + r < z0 || pl.z - r > z1) continue;
            const auto t = town(pl);
            const Settlement& S = t->layout;
            if (S.built == 0) continue;
            const float reach = S.radius + 15.f;
            for (const Street& st : S.streets) {
                if (st.road) continue;
                for (std::size_t i = 0; i + 1 < st.x.size() && st.rank[i + 1] < reach; ++i) {
                    const double ax = pl.x + st.x[i], az = pl.z + st.z[i];
                    if (!in_tile(ax, az)) {
                        flush(st.width, ROUTE_STREET_KIND + st.level, S.population, false);
                        continue;
                    }
                    if (xs.empty()) {
                        xs.push_back(static_cast<float>(ax - x0));
                        zs.push_back(static_cast<float>(az - z0));
                    }
                    xs.push_back(static_cast<float>(pl.x + st.x[i + 1] - x0));
                    zs.push_back(static_cast<float>(pl.z + st.z[i + 1] - z0));
                }
                flush(st.width, ROUTE_STREET_KIND + st.level, S.population, false);
            }
        }
    } else {
        std::vector<RouteRef> routes;
        routes_in(x0, z0, x1, z1, what == 4, routes);
        for (const RouteRef& rr : routes) {
            const Route& r = *rr.route;
            if (what != (r.kind == ROUTE_RAIL ? 2 : (r.kind == ROUTE_TRACK ? 4 : 1))) continue;
            const float width = r.kind == ROUTE_HIGHWAY ? 12.f : (r.kind == ROUTE_ROAD ? 6.f : (r.kind == ROUTE_RAIL ? 5.f : 3.5f));
            const std::size_t n = r.x.size();
            for (std::size_t i = 0; i < n; i += stride) {
                const std::size_t j = std::min(i + stride, n - 1);
                const double ax = r.x[i] + rr.shift, az = r.z[i];
                if (!in_tile(ax, az) || j == i) {
                    flush(width, r.kind, r.importance, false);
                    continue;
                }
                if (xs.empty()) {
                    xs.push_back(static_cast<float>(ax - x0));
                    zs.push_back(static_cast<float>(az - z0));
                }
                xs.push_back(static_cast<float>(r.x[j] + rr.shift - x0));
                zs.push_back(static_cast<float>(r.z[j] - z0));
            }
            flush(width, r.kind, r.importance, false);
        }
    }
    stats_.ribbons_built.fetch_add(1);
    stats_.ribbon_ms_x1000.fetch_add(static_cast<std::uint64_t>(ms_since(t0) * 1000.0));
    return rb;
}

std::vector<Label> Planet::labels(double x0, double z0, double x1, double z1, float min_population, int max_count) const {
    std::vector<Place> seats;
    seats_in(x0, z0, x1, z1, seats);
    std::vector<Label> out;
    for (const Place& s : seats)
        if (s.population >= min_population) out.push_back({ locs_[s.location].name, s.x, s.z, s.population, s.location });
    std::sort(out.begin(), out.end(), [](const Label& a, const Label& b) { return a.population > b.population || (a.population == b.population && a.location < b.location); });
    if (static_cast<int>(out.size()) > max_count) out.resize(static_cast<std::size_t>(max_count));
    return out;
}

std::pair<float, float> Planet::drawn_ground(double x, double z, int level) {
    PageGround g(*this, made_level(x, z, level));  // labels and picking run on the main thread
    return { g.height(x, z), g.water_level(x, z) };
}

bool Planet::ray_ground(const std::array<double, 3>& o, const std::array<double, 3>& d, float exag, int level, double step, float top,
    std::array<double, 3>& hit) {
    if (d[1] >= 0.0) return false;
    const int first = std::clamp(level, 0, PAGE_LEVELS - 1);
    std::vector<PageGround> grounds;
    grounds.reserve(static_cast<std::size_t>(PAGE_LEVELS - first));
    for (int l = first; l < PAGE_LEVELS; ++l) grounds.emplace_back(*this, l);
    auto at = [&](double t) { return o[1] + d[1] * t; };
    auto below = [&](double t) {
        const double x = o[0] + d[0] * t, z = o[2] + d[2] * t;
        if (!grounds[0].inside(x, z)) return false;
        const PageGround& g = grounds[static_cast<std::size_t>(made_level(x, z, first) - first)];
        return at(t) <= std::max(g.height(x, z), g.water_level(x, z)) * exag;
    };
    // nothing rises above top, and no water surface or depression the view draws sinks this low
    constexpr double FLOOR = -500.0;
    double t = std::max(0.0, (static_cast<double>(top) * exag - o[1]) / d[1]);
    const double t_end = (FLOOR * exag - o[1]) / d[1];
    for (; t <= t_end; t += step) {
        if (!below(t)) continue;
        double lo = std::max(0.0, t - step), hi = t;
        for (int k = 0; k < 16; ++k) {
            const double mid = 0.5 * (lo + hi);
            (below(mid) ? hi : lo) = mid;
        }
        hit = { o[0] + d[0] * hi, at(hi) / exag, o[2] + d[2] * hi };
        return true;
    }
    return false;
}

}
