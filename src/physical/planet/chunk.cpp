#include "planet.h"

#include "../core/hash.h"
#include "../core/noise.h"
#include "../meshgen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace rota::physical::planet {

using noise::lerp;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// Settlements are symbols at map scale, larger than life: buildings a few pixels each, packed around the
// place's landmark, the whole shrinking slowly on screen as the view pulls back. rf_object.gdshaderinc
// mirrors REF_MPP, UNIT_PX and SHRINK.
constexpr double REF_MPP = 96.0;           // the symbol scale of the closest gameplay zoom (level 5)
constexpr double UNIT_PX = 8.0;            // pixels between neighbouring buildings at REF_MPP
constexpr double SHRINK = 0.25;            // that spacing on screen falls as (mpp / REF_MPP)^-SHRINK
constexpr double CELL_M = 11.0;            // the life-size plot a building's dims() fill, drawn one unit wide
constexpr float SHOW_GROWTH = 1.1f;        // how many more townspeople a seat needs further out, as a power of the zoom
constexpr int SHOW_LEAD = 1;               // symbol levels a seat stays drawn past where its townspeople alone would drop it
constexpr int MAX_BUILDINGS = 120;
constexpr float CASTLE_PEOPLE = 30000.f;   // towns this large have a castle, and walls before WALL_ERA
constexpr float CATHEDRALS_PEOPLE = 100000.f;
constexpr float WALL_ERA = 2.8f;
constexpr float PI_F = 3.14159265f;

// The ground as the view draws it at one page level: what objects stand on, so they sit on the terrain.
class PageGround final : public ScatterGround {
public:
    // made: read only pages already made (see Planet::made_page), as the main thread must
    PageGround(Planet& planet, int level, bool made = false) : P(planet), level_(level), made_(made), t_(texel_size(level)), ps_(page_size(level)) {}

    bool inside(double, double z) const { return z >= 0.0 && z < P.depth_m(); }
    GroundSample sample(double x, double z) const override {
        Tap q = tap(x, z);
        auto ch = [&](const std::vector<std::uint8_t>& v, int c) {
            auto at = [&](std::size_t o) { return static_cast<float>(v[o * 4 + static_cast<std::size_t>(c)]); };
            return lerp(lerp(at(q.o00), at(q.o10), q.tx), lerp(at(q.o01), at(q.o11), q.tx), q.tz) / 255.f;
        };
        const PageData& d = *q.page;
        return { ch(d.b, 0) * 60.f - 25.f, ch(d.b, 1) * 2.f };
    }
    float height(double x, double z) const override { return hw(x, z, 0); }
    float water_level(double x, double z) const { return hw(x, z, 1); }
    std::pair<float, float> hw_pair(double x, double z) const {
        Tap q = tap(x, z);
        auto ch = [&](int c) {
            auto at = [&](std::size_t o) { return q.page->hw[o * 2 + static_cast<std::size_t>(c)]; };
            return lerp(lerp(at(q.o00), at(q.o10), q.tx), lerp(at(q.o01), at(q.o11), q.tx), q.tz);
        };
        return { ch(0), ch(1) };
    }
    bool water(double x, double z) const {
        const auto [h, wl] = hw_pair(x, z);
        return h < wl + 0.3f;
    }

private:
    struct Tap {
        const PageData* page;
        std::size_t o00, o10, o01, o11;
        float tx, tz;
    };
    Planet& P;
    int level_;
    bool made_;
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
        recent_.emplace_back(key, made_ ? P.made_page(level_, px, pz) : P.page(level_, px, pz));
        return *recent_.back().second;
    }
    Tap tap(double x, double z) const {
        double lx, lz;
        Tap q;
        q.page = &page_at(x, z, lx, lz);
        // data texel j is centred (j + 0.5) texels in; page index i = j + PAGE_GUTTER
        const double u = lx / t_ + PAGE_GUTTER - 0.5, v = lz / t_ + PAGE_GUTTER - 0.5;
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

double symbol_mpp(int k) { return 3.0 * static_cast<double>(1 << k); } // planet_view.gd's SYMBOL_BASE_MPP
double zoom_out(int k) { return std::max(symbol_mpp(k) / REF_MPP, 1.0); }
// Metres between a settlement's neighbouring buildings at symbol level k.
double unit_m(int k) { return UNIT_PX * symbol_mpp(k) * std::pow(zoom_out(k), -SHRINK); }

// How many buildings a settlement of this many townspeople shows at level k: fewer as it shrinks on
// screen, since each stays a few pixels across.
float buildings_at(float people, int k) {
    const float base = std::clamp(2.2f * std::pow(people / 1000.f, 0.62f), 2.f, static_cast<float>(MAX_BUILDINGS));
    return base * static_cast<float>(std::pow(zoom_out(k), -2.0 * SHRINK));
}

bool shown_at(float people, int k, float town_people) {
    return people >= town_people * static_cast<float>(std::pow(zoom_out(std::max(k - SHOW_LEAD, 0)), SHOW_GROWTH)) && buildings_at(people, k) >= 1.f;
}

// The largest settlement's radius at level k, in level units, walls included.
double radius_units(int k) { return std::sqrt(MAX_BUILDINGS / PI_F) * 1.8 * std::pow(zoom_out(k), -SHRINK) + 3.0; }

// Where the symbol scale goes: a settlement's building as its level and its offset from the settlement's
// anchor in quarter level units, negated so rf_object.gdshaderinc can tell.
float pack_offset(int k, double u, double v) {
    auto q = [](double x) { return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(x * 4.0)) + 512, 0, 1023)); };
    return -static_cast<float>(static_cast<std::uint32_t>(k) | (q(u) << 4) | (q(v) << 14));
}

struct Slot {
    double u = 0.0, v = 0.0;   // level units from the anchor, along world x and z
    int kind = B_HOUSE;
    float angle = 0.f, width = 8.f, depth = 8.f, lit = 0.4f;
    std::uint32_t hash = 0;
};

void dims(int kind, float& w, float& d) {
    switch (kind) {
    case B_CHURCH: w = 19.f; d = 11.f; break;
    case B_TEMPLE: w = 18.f; d = 12.f; break;
    case B_TOWER: w = 10.f; d = 10.f; break;
    case B_TOWNHOUSE: w = 9.f; d = 10.f; break;
    case B_APARTMENT: w = 12.f; d = 11.f; break;
    case B_VILLA: w = 11.f; d = 9.f; break;
    case B_BARN: w = 10.f; d = 6.f; break;
    case B_COTTAGE: w = 7.f; d = 6.f; break;
    case B_WAREHOUSE: w = 11.f; d = 8.f; break;
    default: w = 8.f; d = 8.f; break;
    }
}

// A settlement's buildings at level k. Cells of a grid turned to the place's own angle are taken in rank
// order, nearness to the anchor roughened by a noise of the place's own, skipping water, so a port
// spreads along its shore. Ranks are measured at the closest zoom's scale, so the shape holds as the
// view pulls back, and growth only adds cells at the fringe. dry(u, v) tells whether a point in level
// units from the anchor is on land.
template <typename Dry>
std::vector<Slot> settlement_layout(const Place& pl, int k, float era, Dry dry) {
    std::vector<Slot> out;
    const int n = static_cast<int>(buildings_at(pl.population, k) + 0.5f);
    if (n < 1) return out;
    const double s = std::pow(zoom_out(k), -SHRINK); // a level cell spans 1 / s cells of the closest zoom
    const std::uint32_t seed = pl.seed;
    const float turn = unit(rehash(seed, 40)) * 0.5f * PI_F;
    const float stretch = unit(rehash(seed, 42)) * PI_F, aspect = 0.6f + 0.4f * unit(rehash(seed, 41));
    const float ox = 97.f * unit(rehash(seed, 43)), oz = 97.f * unit(rehash(seed, 44));
    const float ct = std::cos(turn), st = std::sin(turn), cs = std::cos(stretch), ss = std::sin(stretch);
    const int R = static_cast<int>(std::ceil(std::sqrt(n / PI_F) * 1.8f)) + 2;
    struct Cell {
        float score;
        int i, j;
    };
    std::vector<Cell> cells;
    cells.reserve(static_cast<std::size_t>((2 * R + 1) * (2 * R + 1)));
    for (int j = -R; j <= R; ++j)
        for (int i = -R; i <= R; ++i) {
            const float bu = static_cast<float>(i / s), bv = static_cast<float>(j / s);
            const float a = bu * cs + bv * ss, b = (bv * cs - bu * ss) / aspect;
            const float d = std::sqrt(a * a + b * b);
            cells.push_back({ d + 1.5f * noise::fbm(bu * 0.28f + ox, bv * 0.28f + oz, 2, seed) * (1.f + 0.1f * d), i, j });
        }
    std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) {
        if (a.score != b.score) return a.score < b.score;
        return a.j != b.j ? a.j < b.j : a.i < b.i;
    });
    const bool castle = pl.population >= CASTLE_PEOPLE, cathedrals = pl.population >= CATHEDRALS_PEOPLE;
    const int landmark = era < 0.7f ? B_TEMPLE : B_CHURCH;
    for (const Cell& c : cells) {
        if (static_cast<int>(out.size()) >= n) break;
        const std::uint32_t h = hash2(c.i, c.j, seed ^ SALT_BUILDING);
        const float ju = (unit(rehash(h, 1)) - 0.5f) * 0.4f, jv = (unit(rehash(h, 2)) - 0.5f) * 0.4f;
        const float gu = static_cast<float>(c.i) + ju, gv = static_cast<float>(c.j) + jv;
        Slot sl;
        sl.u = gu * ct - gv * st;
        sl.v = gu * st + gv * ct;
        if (!dry(sl.u, sl.v)) continue;
        const int r = static_cast<int>(out.size());
        const float share = static_cast<float>(r) / static_cast<float>(n);
        if (r == 0) sl.kind = landmark;
        else if (r == 1 && castle) sl.kind = B_TOWER;
        else if (share < 0.35f) {
            if (cathedrals && r % 9 == 4) sl.kind = landmark;
            else if (era >= 3.2f && cathedrals) sl.kind = B_APARTMENT;
            else sl.kind = era >= 1.2f ? B_TOWNHOUSE : B_HOUSE;
        } else if (share < 0.8f || n < 4) {
            sl.kind = unit(rehash(h, 3)) < 0.08f ? B_VILLA : B_HOUSE;
        } else {
            sl.kind = n <= 8 && unit(rehash(h, 3)) < 0.35f ? B_BARN : B_COTTAGE;
        }
        dims(sl.kind, sl.width, sl.depth);
        const float size = 0.85f + 0.3f * unit(rehash(h, 4));
        sl.width *= size;
        sl.depth *= size;
        sl.angle = turn + (unit(rehash(h, 5)) < 0.5f ? 0.f : 0.5f * PI_F) + (unit(rehash(h, 6)) - 0.5f) * 0.25f;
        sl.lit = 0.3f + 0.4f * unit(rehash(h, 7));
        sl.hash = h;
        out.push_back(sl);
    }
    if (!castle || era >= WALL_ERA || out.size() < 6) return out;

    // walls around the town: in each direction, just outside its farthest building that way
    const int segs = std::max(10, static_cast<int>(std::sqrt(static_cast<float>(out.size())) * 4.f));
    std::vector<float> reach(static_cast<std::size_t>(segs), 0.f);
    for (const Slot& sl : out) {
        const float a = std::atan2(static_cast<float>(sl.v), static_cast<float>(sl.u));
        const float d = static_cast<float>(std::hypot(sl.u, sl.v));
        for (int q = -1; q <= 1; ++q) {
            const int m = ((static_cast<int>(std::floor((a / (2.f * PI_F) + 0.5f) * segs)) + q) % segs + segs) % segs;
            reach[static_cast<std::size_t>(m)] = std::max(reach[static_cast<std::size_t>(m)], d);
        }
    }
    auto corner = [&](int m, double& u, double& v) {
        const int a = (m + segs) % segs, b = (m - 1 + segs) % segs;
        const float r = std::max(reach[static_cast<std::size_t>(a)], reach[static_cast<std::size_t>(b)]) + 0.9f;
        const float ang = (static_cast<float>(m) / static_cast<float>(segs) - 0.5f) * 2.f * PI_F;
        u = r * std::cos(ang);
        v = r * std::sin(ang);
    };
    for (int m = 0; m < segs; ++m) {
        double u0, v0, u1, v1;
        corner(m, u0, v0);
        corner(m + 1, u1, v1);
        Slot w;
        w.u = 0.5 * (u0 + u1);
        w.v = 0.5 * (v0 + v1);
        if (!dry(w.u, w.v)) continue;
        w.kind = B_WALL;
        w.angle = static_cast<float>(std::atan2(v1 - v0, u1 - u0));
        w.width = static_cast<float>(std::hypot(u1 - u0, v1 - v0) * CELL_M) + 1.5f;
        w.depth = 2.5f;
        w.hash = hash2(m, 0, seed ^ SALT_BUILDING);
        out.push_back(w);
    }
    return out;
}

} // namespace

int last_symbol_level(float townspeople, float town_people) {
    for (int k = MAX_SYMBOL_LEVEL; k >= 0; --k)
        if (shown_at(townspeople, k, town_people)) return k;
    return -1;
}

// Settlements whose buildings can reach a point lie within this of it, at level k.
double Planet::settlement_reach(int k) const { return 2.0 * radius_units(k) * unit_m(k); }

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
    sc.origin_x = x0;
    sc.origin_z = z0;
    sc.p = p.scatter;
    sc.era = era_now;

    const double unit = unit_m(k);
    const double reach = settlement_reach(k);
    sc.p.building_scale *= static_cast<float>(unit / (CELL_M * (1 << k)));
    std::vector<Place> places;
    seats_in(x0 - reach, z0 - reach, x1 + reach, z1 + reach, places);
    for (const Place& pl : places) {
        if (!shown_at(pl.population, k, p.town_people)) continue;
        // a place against the sea grows from its shore, along the coast and inland, not over the water
        double ax = pl.x, az = pl.z;
        {
            constexpr double H = 256.0;
            const auto cd = [&](double x, double z) { return static_cast<double>(coast_distance(x, z, 256.0, p.coast_wander)); };
            const double d = cd(pl.x, pl.z);
            const double r = std::sqrt(buildings_at(pl.population, k) / PI_F) * unit;
            if (d < r) {
                const double gx = (cd(pl.x + H, pl.z) - cd(pl.x - H, pl.z)) / (2.0 * H), gz = (cd(pl.x, pl.z + H) - cd(pl.x, pl.z - H)) / (2.0 * H);
                const double g2 = gx * gx + gz * gz;
                if (g2 > 1e-4) {
                    ax -= d * gx / g2;
                    az -= d * gz / g2;
                }
            }
        }
        const auto dry = [&](double u, double v) {
            const double x = ax + u * unit, z = az + v * unit;
            return g.inside(x, z) && !g.water(x, z);
        };
        sc.mediterranean = locs_[pl.location].koppen == K_MEDITERRANEAN;
        for (const Slot& s : settlement_layout(pl, k, era_now, dry)) {
            const double x = ax + s.u * unit, z = az + s.v * unit;
            if (x < x0 || x >= x1 || z < z0 || z >= z1) continue;
            emit_building(sc, g, x, z, s.angle, s.width, s.depth, s.kind, s.hash, s.lit, 0.f, out, count, pack_offset(k, s.u, s.v));
        }
    }
    if (count_out) *count_out = count;
    stats_.chunks_built.fetch_add(1);
    stats_.chunk_ms_x1000.fetch_add(static_cast<std::uint64_t>(ms_since(t0) * 1000.0));
    return out;
}

// A chunk reads the pages under it (to a texel past its edge) and the settlements whose buildings can
// reach it. Places stand within BORDER_WANDER of their pixels.
double Planet::chunk_reach(int k) const {
    const int pl = page_level_for_symbol(k);
    const double pages = page_reach(pl) + std::max(0.0, page_size(pl) - chunk_size(k)) + texel_size(pl);
    return std::max(pages, BORDER_WANDER + settlement_reach(k));
}

// A ribbon tile draws the roads through it, which stay within BORDER_WANDER of their locations.
double Planet::ribbon_reach() const { return BORDER_WANDER; }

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
                const int node = river_node(pix(wrap_px(pxu), py));
                if (node < 0) continue;
                const RiverNode& nd = rivers_[static_cast<std::size_t>(node)];
                if (nd.km2 < min_km2) continue;
                const auto line = river_line(node);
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
    } else {
        std::vector<RouteRef> routes;
        routes_in(x0, z0, x1, z1, routes);
        for (const RouteRef& rr : routes) {
            const Route& r = *rr.route;
            if (what != (r.kind == ROUTE_RAIL ? 2 : 1)) continue;
            const float width = r.kind == ROUTE_HIGHWAY ? 12.f : (r.kind == ROUTE_ROAD ? 6.f : 5.f);
            const float importance = static_cast<float>(rr.last_level);
            const std::size_t n = r.x.size();
            for (std::size_t i = 0; i < n; i += stride) {
                const std::size_t j = std::min(i + stride, n - 1);
                const double ax = r.x[i] + rr.shift, az = r.z[i];
                if (!in_tile(ax, az) || j == i) {
                    flush(width, r.kind, importance, false);
                    continue;
                }
                if (xs.empty()) {
                    xs.push_back(static_cast<float>(ax - x0));
                    zs.push_back(static_cast<float>(az - z0));
                }
                xs.push_back(static_cast<float>(r.x[j] + rr.shift - x0));
                zs.push_back(static_cast<float>(r.z[j] - z0));
            }
            flush(width, r.kind, importance, false);
        }
    }
    stats_.ribbons_built.fetch_add(1);
    stats_.ribbon_ms_x1000.fetch_add(static_cast<std::uint64_t>(ms_since(t0) * 1000.0));
    return rb;
}

std::vector<Label> Planet::labels(double x0, double z0, double x1, double z1, int k, int page_level, double mpp, int max_count) {
    const Params p = params();
    const float town_people = p.town_people;
    const float min_pop = town_people * static_cast<float>(std::pow(zoom_out(std::max(k - SHOW_LEAD, 0)), SHOW_GROWTH));
    const double unit_px = UNIT_PX * std::pow(std::max(mpp / REF_MPP, 1.0), -SHRINK);
    std::vector<Label> out;
    const int bins_x = W_ / 16;
    const double bin_m = 16.0 * PIXEL_M;
    const int bx0 = static_cast<int>(std::floor(x0 / bin_m)), bx1 = static_cast<int>(std::floor(x1 / bin_m));
    const int bz0 = std::max(0, static_cast<int>(std::floor(z0 / bin_m))), bz1 = std::min((H_ - 1) / 16, static_cast<int>(std::floor(z1 / bin_m)));
    {
        std::shared_lock lock(state_mutex_);
        for (int bz = bz0; bz <= bz1; ++bz) {
            for (int bx = bx0; bx <= bx1; ++bx) {
                const int wb = ((bx % bins_x) + bins_x) % bins_x;
                const auto it = seat_bins_.find(static_cast<std::uint32_t>(bz) * 4096U + static_cast<std::uint32_t>(wb));
                if (it == seat_bins_.end()) continue;
                const double xshift = (bx - wb) * bin_m;
                for (const std::uint32_t l : it->second) {
                    const float pop = state_[l].population * urban_share(state_[l]);
                    if (pop < min_pop) continue;
                    const LocationGeo& g = locs_[l];
                    const double sx = g.seat_x + xshift, sz = g.seat_z;
                    if (sx < x0 || sx >= x1 || sz < z0 || sz >= z1) continue;
                    if (buildings_at(pop, k) < 1.f) continue;
                    int last = k;
                    while (last < 2 * MAX_SYMBOL_LEVEL && shown_at(pop, last + 1, town_people)) ++last;
                    const double r = std::sqrt(buildings_at(pop, k) / PI_F) + 0.5;
                    out.push_back({ g.name, sx, sz, 0.f, pop, l, last - k, static_cast<float>(r * unit_px) });
                }
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const Label& a, const Label& b) { return a.population > b.population || (a.population == b.population && a.location < b.location); });
    if (static_cast<int>(out.size()) > max_count) out.resize(static_cast<std::size_t>(max_count));
    const int first = std::clamp(page_level, 0, PAGE_LEVELS - 1);
    std::vector<int> lvls(out.size());
    {
        std::lock_guard lock(page_mutex_);
        for (std::size_t i = 0; i < out.size(); ++i) lvls[i] = made_level_locked(out[i].x, out[i].z, first);
    }
    std::vector<PageGround> grounds;
    grounds.reserve(static_cast<std::size_t>(PAGE_LEVELS - first));
    for (int l = first; l < PAGE_LEVELS; ++l) grounds.emplace_back(*this, l, true);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto [h, wl] = grounds[static_cast<std::size_t>(lvls[i] - first)].hw_pair(out[i].x, out[i].z);
        out[i].y = std::max(h, wl);
    }
    return out;
}

std::pair<float, float> Planet::drawn_ground(double x, double z, int level) {
    PageGround g(*this, made_level(x, z, level), true);  // labels and picking run on the main thread
    return g.hw_pair(x, z);
}

bool Planet::ray_ground(const std::array<double, 3>& o, const std::array<double, 3>& d, float exag, int level, double step, float top,
    std::array<double, 3>& hit) {
    if (d[1] >= 0.0) return false;
    const int first = std::clamp(level, 0, PAGE_LEVELS - 1);
    std::vector<PageGround> grounds;
    grounds.reserve(static_cast<std::size_t>(PAGE_LEVELS - first));
    for (int l = first; l < PAGE_LEVELS; ++l) grounds.emplace_back(*this, l, true);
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
