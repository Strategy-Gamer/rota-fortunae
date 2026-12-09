#include "planet.h"

#include "../core/hash.h"
#include "../core/noise.h"
#include "../core/parallel.h"
#include "map/map_builder.h"
#include "utility/packed_color.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <queue>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace rota::physical::planet {

using noise::saturate;
using noise::smoothstep;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
constexpr float PI = 3.14159265f;
constexpr int FLAT_WANDER_PX = 8;   // map pixels between the noise lattice points that steer rivers across flats
constexpr float BRANCH_SOURCE = 4.f; // a branch leaves a river carrying at least this many times its own water
constexpr float BRANCH_RISE = 25.f;  // metres a branch's upstream end may stand above the river it leaves
constexpr float LINE_CARVE = 150.f;  // metres a river's valley floor lies below its pixel's mean height

std::vector<std::string> split(const std::string& line, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : line) {
        if (ch == sep) {
            out.push_back(cur);
            cur.clear();
        } else if (ch != '\r') {
            cur.push_back(ch);
        }
    }
    out.push_back(cur);
    return out;
}

// "#rrggbb", packed as the geography stores display colours
std::uint32_t parse_color(const std::string& s) {
    std::uint32_t v = 0;
    for (char ch : s) {
        if (ch == '#') continue;
        v <<= 4;
        if (ch >= '0' && ch <= '9') v |= static_cast<std::uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') v |= static_cast<std::uint32_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') v |= static_cast<std::uint32_t>(ch - 'A' + 10);
    }
    return pack_rgb(v >> 16, v >> 8, v);
}

template <std::size_t N>
std::uint8_t lookup(const std::string& s, const std::array<const char*, N>& names) {
    for (std::size_t i = 0; i < N; ++i)
        if (s == names[i]) return static_cast<std::uint8_t>(i);
    return 0;
}

// Squared distance transform of one line (Felzenszwalb and Huttenlocher), f in, d out.
void edt_1d(const std::vector<float>& f, std::vector<float>& d, std::vector<int>& v, std::vector<float>& z) {
    const int n = static_cast<int>(f.size());
    d.resize(static_cast<std::size_t>(n));
    v.resize(static_cast<std::size_t>(n));
    z.resize(static_cast<std::size_t>(n) + 1);
    int k = 0;
    v[0] = 0;
    z[0] = -1e30f;
    z[1] = 1e30f;
    for (int q = 1; q < n; ++q) {
        float s;
        while (true) {
            const int p = v[static_cast<std::size_t>(k)];
            s = ((f[static_cast<std::size_t>(q)] + static_cast<float>(q * q)) - (f[static_cast<std::size_t>(p)] + static_cast<float>(p * p))) / static_cast<float>(2 * q - 2 * p);
            if (s <= z[static_cast<std::size_t>(k)] && k > 0) {
                --k;
                continue;
            }
            break;
        }
        ++k;
        v[static_cast<std::size_t>(k)] = q;
        z[static_cast<std::size_t>(k)] = s;
        z[static_cast<std::size_t>(k) + 1] = 1e30f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[static_cast<std::size_t>(k) + 1] < static_cast<float>(q)) ++k;
        const int p = v[static_cast<std::size_t>(k)];
        d[static_cast<std::size_t>(q)] = static_cast<float>((q - p) * (q - p)) + f[static_cast<std::size_t>(p)];
    }
}

// Annual mean sea-level temperature by latitude, degrees C.
float sea_level_temperature(float lat) {
    static constexpr float T[10] = { 26.5f, 26.f, 24.5f, 20.f, 14.5f, 8.5f, 2.f, -6.f, -15.f, -22.f }; // every 10 degrees
    const float a = std::min(std::fabs(lat), 89.9f) / 10.f;
    const int i = static_cast<int>(a);
    return T[i] + (T[std::min(i + 1, 9)] - T[i]) * (a - static_cast<float>(i));
}

} // namespace

double Planet::wrap_x(double x) const {
    const double w = width_m();
    x = std::fmod(x, w);
    return x < 0.0 ? x + w : x;
}

std::size_t Planet::macro_bytes() const {
    std::size_t b = geo_.pixel_location.size() * sizeof(map::LocationID) + dem_.size() * sizeof(float) + (bound_dem_.size() + bound_amp_.size()) * sizeof(float);
    b += sdf_.size() + wl_index_.size() * sizeof(std::uint16_t) + amp_.size() + tsea_.size() + moist_.size() + landform_.size();
    b += rivers_.size() * sizeof(RiverNode) + river_bits_.size() * 12 + river_of_rank_.size() * sizeof(int) + edges_.size() * sizeof(TrunkEdge);
    return b;
}

bool Planet::load(const std::uint8_t* rgb, int width, int height, const std::string& locations_text, const std::string& straits_text,
    const std::uint8_t* height_rgb, int height_w, int height_h, float height_offset, float height_scale, const std::string& planet_csv,
    std::string* error) {
    const auto t_all = Clock::now();
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        W_ = H_ = 0;
        return false;
    };
    auto t0 = Clock::now();
    map::LocationData data;
    if (!map::MapBuilder::parse_location_data(locations_text, straits_text, data, error)) return fail(error ? *error : "bad location data");
    geo_.clear();
    if (!map::MapBuilder::build_from_rgb8(geo_, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), rgb,
            static_cast<std::size_t>(width) * height * 3, data, error))
        return fail(error ? *error : "bad location map");
    W_ = width;
    H_ = height;
    // pages wrap east-west only if a whole number of the largest fit across the map
    const double top = page_size(PAGE_LEVELS - 1);
    if (std::fabs(width_m() / top - std::round(width_m() / top)) > 1e-9) return fail("map width does not divide into level-10 pages");
    if (height_w != W_ || height_h != H_) return fail("height map size differs from the location map");

    const std::uint32_t L = geo_.location_count();
    locs_.assign(L, LocationGeo{});
    std::unordered_map<std::uint32_t, std::uint32_t> by_colour;
    for (std::uint32_t i = 0; i < L; ++i) by_colour[geo_.display_color_rgb[i]] = i;
    {
        std::istringstream in(locations_text);
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            const auto f = split(line, ';');
            if (f.size() < 2) continue;
            const auto it = by_colour.find(parse_color(f[0]));
            if (it != by_colour.end()) locs_[it->second].name = f[1];
        }
    }
    {
        static constexpr std::array<const char*, K_COUNT> KOPPEN = { "ocean", "tropical_wet", "savanna", "desert", "steppe", "mediterranean",
            "humid_subtropical", "oceanic", "continental", "subarctic", "polar" };
        static constexpr std::array<const char*, 6> CLIMATE = { "", "tropical", "arid", "temperate", "continental", "polar" };
        static constexpr std::array<const char*, VEG_COUNT> VEG = { "", "barren", "sparse", "grassland", "lush", "woods", "forested", "jungle" };
        static constexpr std::array<const char*, 6> TOPO = { "", "dunes", "flatland", "hills", "mountains", "wetlands" };
        std::istringstream in(planet_csv);
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            const auto f = split(line, ';');
            if (f.size() < 11) continue;
            const auto it = by_colour.find(parse_color(f[0]));
            if (it == by_colour.end()) continue;
            LocationGeo& g = locs_[it->second];
            g.lat = std::strtof(f[1].c_str(), nullptr);
            g.lon = std::strtof(f[2].c_str(), nullptr);
            g.koppen = lookup(f[3], KOPPEN);
            g.climate = lookup(f[4], CLIMATE);
            g.vegetation = lookup(f[5], VEG);
            g.topography = lookup(f[6], TOPO);
            g.relief = std::strtof(f[8].c_str(), nullptr);
            g.water_level = std::strtof(f[9].c_str(), nullptr);
            g.coastal = f[10] == "1";
        }
        std::uint32_t missing = 0;
        for (std::uint32_t l = 0; l < L; ++l) missing += geo_.is_land(l) && locs_[l].climate == CL_NONE ? 1U : 0U;
        if (missing > 0) return fail(std::to_string(missing) + " land locations have no row in the planet's locations.csv");
        // the equator: where latitude, fitted against the rows of the land locations near it, is 0
        double n = 0.0, sl = 0.0, sy = 0.0, sll = 0.0, sly = 0.0;
        for (std::uint32_t l = 0; l < L; ++l) {
            if (!geo_.is_land(l) || std::fabs(locs_[l].lat) > 10.f) continue;
            const double lat = locs_[l].lat, y = geo_.centroid_y[l];
            n += 1.0;
            sl += lat;
            sy += y;
            sll += lat * lat;
            sly += lat * y;
        }
        if (n < 2.0) return fail("no land locations near the equator to place it by");
        const double slope = (n * sly - sl * sy) / (n * sll - sl * sl);
        equator_z_ = (sy - slope * sl) / n * PIXEL_M;
    }
    timings_.geography = ms_since(t0);

    t0 = Clock::now();
    const std::size_t n = static_cast<std::size_t>(W_) * H_;
    dem_.resize(n);
    std::vector<std::uint8_t> lines(n);
    for (std::size_t i = 0; i < n; ++i) {
        const float v = static_cast<float>(height_rgb[i * 3] * 256 + height_rgb[i * 3 + 1]);
        dem_[i] = v / height_scale - height_offset;
        lines[i] = height_rgb[i * 3 + 2];
    }
    timings_.height = ms_since(t0);

    t0 = Clock::now();
    build_coast();
    timings_.coast = ms_since(t0);
    t0 = Clock::now();
    build_climate();
    timings_.climate = ms_since(t0);
    t0 = Clock::now();
    build_drainage(lines);
    build_landform();
    build_bounds();
    timings_.drainage = ms_since(t0);
    t0 = Clock::now();
    state_.assign(L, WorldState::Location{});
    top_.assign(static_cast<std::size_t>(pages_x(PAGE_LEVELS - 1) * pages_z(PAGE_LEVELS - 1)), nullptr);
    build_places();
    mock_state();
    timings_.places = ms_since(t0);
    timings_.total = ms_since(t_all);
    return true;
}

void Planet::build_coast() {
    const std::size_t n = static_cast<std::size_t>(W_) * H_;
    std::vector<std::uint8_t> water(n);
    for (std::size_t i = 0; i < n; ++i) water[i] = geo_.kind[geo_.pixel_location[i]] == map::LocationKind::Sea ? 1 : 0;

    // distance from each pixel centre to the nearest pixel of the other kind, wrapping east-west
    constexpr int PAD = 16;
    constexpr float FAR = 1e9f;
    auto distance_to = [&](std::uint8_t target, std::vector<float>& out) {
        out.assign(n, 0.f);
        std::vector<float> col(n);
        parallel_ranges(H_, [&](int y0, int y1) {
            std::vector<float> f(static_cast<std::size_t>(W_ + 2 * PAD)), d, zz;
            std::vector<int> v;
            for (int y = y0; y < y1; ++y) {
                for (int x = -PAD; x < W_ + PAD; ++x) f[static_cast<std::size_t>(x + PAD)] = water[pix(wrap_px(x), y)] == target ? 0.f : FAR;
                edt_1d(f, d, v, zz);
                for (int x = 0; x < W_; ++x) col[pix(x, y)] = d[static_cast<std::size_t>(x + PAD)];
            }
        });
        parallel_ranges(W_, [&](int x0, int x1) {
            std::vector<float> f(static_cast<std::size_t>(H_)), d, zz;
            std::vector<int> v;
            for (int x = x0; x < x1; ++x) {
                for (int y = 0; y < H_; ++y) f[static_cast<std::size_t>(y)] = col[pix(x, y)];
                edt_1d(f, d, v, zz);
                for (int y = 0; y < H_; ++y) out[pix(x, y)] = std::sqrt(std::min(d[static_cast<std::size_t>(y)], 4096.f));
            }
        });
    };
    std::vector<float> to_water, to_land;
    distance_to(1, to_water);
    distance_to(0, to_land);
    std::vector<float>& sd = to_water;  // signed, in pixels
    for (std::size_t i = 0; i < n; ++i) sd[i] = water[i] ? -(to_land[i] - 0.5f) : to_water[i] - 0.5f;

    // That distance is to the pixels' staircase. Near the coast it is to a smooth shore instead: the
    // marching-squares line through the midpoints between pixel centres of either kind, rounded into
    // the quadratic B-spline it is the control polygon of. The B-spline stays within a quarter pixel of
    // that line, so every pixel centre keeps its side, and an island or strait a pixel wide its pixel.
    constexpr float SMOOTH_R = 3.f;  // pixels around each corner of the line whose distance it sets
    std::vector<float>& near = to_land;
    std::fill(near.begin(), near.end(), FAR);
    auto land = [&](int x, int y) { return water[pix(wrap_px(x), y)] == 0; };
    // cell (cx, cy) spans the centres of pixels cx..cx + 1 and cy..cy + 1; its edges are 0 top, 1 right,
    // 2 bottom, 3 left, and the line crosses an edge at its middle
    auto middle = [](int cx, int cy, int e) -> std::array<float, 2> {
        if (e == 0) return { cx + 1.f, cy + 0.5f };
        if (e == 1) return { cx + 1.5f, cy + 1.f };
        if (e == 2) return { cx + 1.f, cy + 1.5f };
        return { cx + 0.5f, cy + 1.f };
    };
    // the other end of the line's segment in the cell from edge e; where water meets only at a corner it
    // stays joined, as a strait
    auto partner = [&](int cx, int cy, int e) {
        const bool a = land(cx, cy), b = land(cx + 1, cy), c = land(cx, cy + 1), d = land(cx + 1, cy + 1);
        const bool cross[4] = { a != b, b != d, c != d, a != c };
        if (cross[0] && cross[1] && cross[2] && cross[3]) {
            if (a) return e == 0 ? 3 : e == 3 ? 0 : e == 1 ? 2 : 1;
            return e == 0 ? 1 : e == 1 ? 0 : e == 2 ? 3 : 2;
        }
        for (int k = 0; k < 4; ++k)
            if (k != e && cross[k]) return k;
        return e;
    };
    // the B-spline's piece around corner (ax, ay) of the line, between the middles of its two segments
    auto curve_near = [&](float ax, float ay, std::array<float, 2> prev, std::array<float, 2> next) {
        constexpr int STEPS = 6;
        std::array<float, STEPS + 1> px, pz;
        const float x0 = 0.5f * (prev[0] + ax), z0 = 0.5f * (prev[1] + ay), x2 = 0.5f * (ax + next[0]), z2 = 0.5f * (ay + next[1]);
        for (int k = 0; k <= STEPS; ++k) {
            const float t = static_cast<float>(k) / STEPS, u = 1.f - t;
            px[static_cast<std::size_t>(k)] = u * u * x0 + 2.f * u * t * ax + t * t * x2;
            pz[static_cast<std::size_t>(k)] = u * u * z0 + 2.f * u * t * ay + t * t * z2;
        }
        const int ya = std::max(0, static_cast<int>(std::floor(ay - SMOOTH_R))), yb = std::min(H_ - 1, static_cast<int>(std::ceil(ay + SMOOTH_R)));
        const int xa = static_cast<int>(std::floor(ax - SMOOTH_R)), xb = static_cast<int>(std::ceil(ax + SMOOTH_R));
        for (int y = ya; y <= yb; ++y)
            for (int x = xa; x <= xb; ++x) {
                const float cx = x + 0.5f, cz = y + 0.5f;
                std::array<float, STEPS> ox, oz, d2;
                float least = FAR;
                for (std::size_t k = 0; k < STEPS; ++k) {
                    const float ex = px[k + 1] - px[k], ez = pz[k + 1] - pz[k];
                    const float t = std::clamp(((cx - px[k]) * ex + (cz - pz[k]) * ez) / std::max(ex * ex + ez * ez, 1e-9f), 0.f, 1.f);
                    ox[k] = cx - px[k] - ex * t;
                    oz[k] = cz - pz[k] - ez * t;
                    d2[k] = ox[k] * ox[k] + oz[k] * oz[k];
                    least = std::min(least, d2[k]);
                }
                float best = FAR;
                for (std::size_t k = 0; k < STEPS; ++k) // the slow hypot only for the segments that may be nearest
                    if (d2[k] <= least * 1.001f) best = std::min(best, std::hypot(ox[k], oz[k]));
                float& slot = near[pix(wrap_px(x), y)];
                slot = std::min(slot, best);
            }
    };
    // bands of rows in two passes, every other band at once: a band's corners reach only into its neighbours
    constexpr int BAND = 16;
    const int bands = (H_ + BAND - 1) / BAND;
    for (int pass = 0; pass < 2; ++pass)
        parallel_ranges((bands + 1 - pass) / 2, [&](int b0, int b1) {
            for (int b = b0; b < b1; ++b)
                for (int y = (2 * b + pass) * BAND; y < std::min(H_, (2 * b + pass + 1) * BAND); ++y)
                    for (int x = 0; x < W_; ++x) {
                        if (land(x, y) != land(x + 1, y)) {
                            const auto prev = y >= 1 ? middle(x, y - 1, partner(x, y - 1, 2)) : std::array<float, 2>{ x + 1.f, y + 0.5f };
                            const auto next = y + 1 < H_ ? middle(x, y, partner(x, y, 0)) : std::array<float, 2>{ x + 1.f, y + 0.5f };
                            curve_near(x + 1.f, y + 0.5f, prev, next);
                        }
                        if (y + 1 < H_ && land(x, y) != land(x, y + 1)) {
                            const auto prev = middle(x - 1, y, partner(x - 1, y, 1)), next = middle(x, y, partner(x, y, 3));
                            curve_near(x + 0.5f, y + 1.f, prev, next);
                        }
                    }
        }, 1);
    sdf_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        float s = sd[i];
        // beyond a couple of pixels the staircase and the smooth shore are as far, to a pixel's fraction
        if (near[i] < SMOOTH_R) s += ((water[i] ? -near[i] : near[i]) - s) * (1.f - smoothstep(1.5f, 2.25f, std::fabs(s)));
        sdf_[i] = static_cast<std::int8_t>(std::clamp(std::lround(s * 16.f), -127L, 127L));
    }

    // water bodies by level; land takes the level of the nearest water (breadth first, 8 pixels out)
    water_levels_.assign(1, 0.f);
    wl_index_.assign(n, 0);
    std::vector<int> dist(n, -1);
    std::queue<std::size_t> q;
    std::unordered_map<float, std::uint16_t> level_index{ { 0.f, 0 } };
    std::vector<int> index_of(geo_.location_count(), -1);
    for (std::size_t i = 0; i < n; ++i) {
        if (!water[i]) continue;
        int& at = index_of[geo_.pixel_location[i]];
        if (at < 0) {
            const float lv = locs_[geo_.pixel_location[i]].water_level;
            const auto [it, added] = level_index.try_emplace(lv, static_cast<std::uint16_t>(water_levels_.size()));
            if (added) water_levels_.push_back(lv);
            at = it->second;
        }
        wl_index_[i] = static_cast<std::uint16_t>(at);
        dist[i] = 0;
        q.push(i);
    }
    while (!q.empty()) {
        const std::size_t i = q.front();
        q.pop();
        if (dist[i] >= 8) continue;
        const int x = static_cast<int>(i % static_cast<std::size_t>(W_)), y = static_cast<int>(i / static_cast<std::size_t>(W_));
        for (int k = 0; k < 8; ++k) {
            const int ny = y + DY8[k];
            if (ny < 0 || ny >= H_) continue;
            const std::size_t j = pix(wrap_px(x + DX8[k]), ny);
            if (dist[j] >= 0) continue;
            dist[j] = dist[i] + 1;
            wl_index_[j] = wl_index_[i];
            q.push(j);
        }
    }
}

void Planet::build_climate() {
    const std::size_t n = static_cast<std::size_t>(W_) * H_;
    // per-location values, spread over their pixels, then blurred so they change smoothly across borders
    static constexpr float MOIST[K_COUNT] = { 1.f, 1.8f, 0.85f, 0.08f, 0.3f, 0.55f, 1.15f, 1.25f, 0.9f, 0.85f, 0.7f };
    static constexpr float TSHIFT[K_COUNT] = { 0.f, 0.5f, 0.5f, 1.5f, 0.5f, 1.f, 0.5f, 1.5f, -2.f, -3.f, -4.f };
    static constexpr float PLATEAU_WARMING = 0.002f; // degrees per metre of the broad land height around
    static constexpr float VEG_MOIST[VEG_COUNT] = { 1.f, 0.6f, 0.85f, 1.f, 1.f, 1.15f, 1.15f, 1.25f };
    static constexpr float LUSH_MOIST = 0.45f; // lush land is watered whatever its climate: in a desert, by irrigation
    // relief finer than a pixel: what the map's own relief implies, bounded by the location's topography
    static constexpr float TOPO_MIN[6] = { 0.f, 18.f, 6.f, 90.f, 280.f, 1.5f };
    static constexpr float TOPO_MAX[6] = { 2000.f, 40.f, 45.f, 500.f, 2000.f, 6.f };
    std::vector<float> t(n), m(n), a(n);
    // a class's shift says how its lowland differs; on high ground the height already made the class
    parallel_rows(H_, [&](int y) {
        for (std::size_t i = pix(0, y); i < pix(0, y + 1); ++i) {
            const LocationGeo& g = locs_[geo_.pixel_location[i]];
            t[i] = sea_level_temperature(g.lat) + TSHIFT[g.koppen] * (1.f - smoothstep(1000.f, 3000.f, dem_[i]));
            m[i] = std::max(MOIST[g.koppen] * VEG_MOIST[g.vegetation], g.vegetation == VEG_LUSH ? LUSH_MOIST : 0.f);
        }
    });
    // broad high ground warms the air above it, so plateaus are milder than their height alone says
    {
        constexpr int R = 24; // box radius in pixels, applied twice
        std::vector<float> up(n), tmp(n);
        for (std::size_t i = 0; i < n; ++i) up[i] = std::max(dem_[i], 0.f);
        for (int pass = 0; pass < 2; ++pass) {
            parallel_rows(H_, [&](int y) {
                double s = 0.0;
                for (int d = -R; d <= R; ++d) s += up[pix(wrap_px(d), y)];
                for (int x = 0; x < W_; ++x) {
                    tmp[pix(x, y)] = static_cast<float>(s / (2 * R + 1));
                    s += up[pix(wrap_px(x + R + 1), y)] - up[pix(wrap_px(x - R), y)];
                }
            });
            // down the columns a row at a time, a running sum per column
            parallel_ranges(W_, [&](int x0, int x1) {
                std::vector<double> s(static_cast<std::size_t>(x1 - x0), 0.0);
                for (int d = -R; d <= R; ++d)
                    for (int x = x0; x < x1; ++x) s[static_cast<std::size_t>(x - x0)] += tmp[pix(x, std::clamp(d, 0, H_ - 1))];
                for (int y = 0; y < H_; ++y) {
                    const int add = std::min(y + R + 1, H_ - 1), sub = std::max(y - R, 0);
                    for (int x = x0; x < x1; ++x) {
                        double& c = s[static_cast<std::size_t>(x - x0)];
                        up[pix(x, y)] = static_cast<float>(c / (2 * R + 1));
                        c += tmp[pix(x, add)] - tmp[pix(x, sub)];
                    }
                }
            });
        }
        for (std::size_t i = 0; i < n; ++i) t[i] += PLATEAU_WARMING * up[i];
    }
    // local relief: standard deviation of the 3x3 neighbourhood
    parallel_rows(H_, [&](int y) {
        for (int x = 0; x < W_; ++x) {
            double s = 0.0, s2 = 0.0;
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = std::clamp(y + dy, 0, H_ - 1);
                for (int dx = -1; dx <= 1; ++dx) {
                    const double v = dem_[pix(wrap_px(x + dx), yy)];
                    s += v;
                    s2 += v * v;
                }
            }
            const double var = std::max(0.0, s2 / 9.0 - (s / 9.0) * (s / 9.0));
            const std::uint8_t tp = locs_[geo_.pixel_location[pix(x, y)]].topography;
            a[pix(x, y)] = std::clamp(static_cast<float>(std::sqrt(var)) * 0.7f, TOPO_MIN[tp], TOPO_MAX[tp]);
        }
    });
    auto blur = [&](std::vector<float>& f, int r) {
        std::vector<float> tmp(n);
        parallel_rows(H_, [&](int y) {
            for (int x = 0; x < W_; ++x) {
                float s = 0.f;
                for (int d = -r; d <= r; ++d) s += f[pix(wrap_px(x + d), y)];
                tmp[pix(x, y)] = s / static_cast<float>(2 * r + 1);
            }
        });
        parallel_rows(H_, [&](int y) {
            for (int x = 0; x < W_; ++x) {
                float s = 0.f;
                for (int d = -r; d <= r; ++d) s += tmp[pix(x, std::clamp(y + d, 0, H_ - 1))];
                f[pix(x, y)] = s / static_cast<float>(2 * r + 1);
            }
        });
    };
    blur(t, 2);
    blur(m, 2);
    blur(a, 1);
    tsea_.resize(n);
    moist_.resize(n);
    amp_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        tsea_[i] = static_cast<std::uint8_t>(std::clamp((t[i] + 30.f) * 4.f + 0.5f, 0.f, 255.f));
        moist_[i] = static_cast<std::uint8_t>(std::clamp(m[i] * 100.f + 0.5f, 0.f, 255.f));
        amp_[i] = static_cast<std::uint8_t>(std::clamp(a[i] / 8.f + 0.5f, 0.f, 255.f));
    }
}

void Planet::build_landform() {
    constexpr int NEAR_R = 2;                // box radius, in half-resolution cells, of the land a pixel is measured against (applied twice)
    constexpr float LANDFORM_RELIEF = 60.f;  // metres above the land around that weigh as much as a unit of river nearness
    constexpr float RIVER_PULL = 3.f;
    constexpr float RIVER_REACH = 2.f;       // pixels from the smallest river that its nearness falls by 1/e
    constexpr float RIVER_FULL = 5.f;        // doublings of drainage over a drawn river's at which a river pulls fully
    // measured at half resolution, which also smooths away the map's pixel-to-pixel wobble; only land
    // counts, so a coast doesn't stand high above the sea floor beside it
    const int hw = W_ / 2, hh = H_ / 2;
    const std::size_t hn = static_cast<std::size_t>(hw) * static_cast<std::size_t>(hh);
    auto hix = [&](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(hw) + static_cast<std::size_t>(x); };
    // box blur, east-west wrapping and clamped at the poles, by running sums
    auto box = [&](std::vector<float>& f, int r) {
        std::vector<float> tmp(hn);
        for (int y = 0; y < hh; ++y) {
            double s = 0.0;
            for (int d = -r; d <= r; ++d) s += f[hix((d + hw) % hw, y)];
            for (int x = 0; x < hw; ++x) {
                tmp[hix(x, y)] = static_cast<float>(s);
                s += f[hix((x + r + 1) % hw, y)] - f[hix((x - r + hw) % hw, y)];
            }
        }
        std::vector<double> col(static_cast<std::size_t>(hw), 0.0);
        for (int d = -r; d <= r; ++d)
            for (int x = 0; x < hw; ++x) col[static_cast<std::size_t>(x)] += tmp[hix(x, std::clamp(d, 0, hh - 1))];
        for (int y = 0; y < hh; ++y) {
            const int add = std::min(y + r + 1, hh - 1), sub = std::max(y - r, 0);
            for (int x = 0; x < hw; ++x) {
                f[hix(x, y)] = static_cast<float>(col[static_cast<std::size_t>(x)]);
                col[static_cast<std::size_t>(x)] += tmp[hix(x, add)] - tmp[hix(x, sub)];
            }
        }
    };
    std::vector<float> land(hn, 0.f), sum(hn, 0.f);
    for (int y = 0; y < H_; ++y)
        for (int x = 0; x < W_; ++x)
            if (geo_.kind[geo_.pixel_location[pix(x, y)]] != map::LocationKind::Sea) {
                land[hix(x / 2, y / 2)] += 1.f;
                sum[hix(x / 2, y / 2)] += dem_[pix(x, y)];
            }
    std::vector<float> above(hn);
    for (std::size_t i = 0; i < hn; ++i) above[i] = sum[i] / std::max(land[i], 1.f);
    for (int k = 0; k < 2; ++k) {
        box(land, NEAR_R);
        box(sum, NEAR_R);
    }
    for (std::size_t i = 0; i < hn; ++i) above[i] = land[i] > 0.f ? above[i] - sum[i] / land[i] : 0.f;
    // at a pixel, bilinearly
    auto above_at = [&](std::size_t i) {
        const int x = static_cast<int>(i % static_cast<std::size_t>(W_)), y = static_cast<int>(i / static_cast<std::size_t>(W_));
        const float u = (static_cast<float>(x) - 0.5f) * 0.5f, v = std::clamp((static_cast<float>(y) - 0.5f) * 0.5f, 0.f, static_cast<float>(hh - 1));
        const int c = static_cast<int>(std::floor(u)), r = std::min(static_cast<int>(v), hh - 2);
        const float fu = u - static_cast<float>(c), fv = v - static_cast<float>(r);
        const int c0 = (c + hw) % hw, c1 = (c + 1) % hw;
        return noise::lerp(noise::lerp(above[hix(c0, r)], above[hix(c1, r)], fu), noise::lerp(above[hix(c0, r + 1)], above[hix(c1, r + 1)], fu), fv);
    };

    // people farm along rivers: a pixel's nearness to one, drawing harder and reaching farther from a bigger river
    std::vector<float> near(dem_.size(), 0.f);
    parallel_ranges(H_, [&](int y0, int y1) { // each band of rows takes every river that reaches it
        for (const RiverNode& nd : rivers_) {
            const float size = std::log2(1.f + nd.km2 / RIVER_KM2);
            const float pull = std::min(size / RIVER_FULL, 1.f), reach = RIVER_REACH * (1.f + 0.5f * size);
            const int cx = static_cast<int>(std::floor(nd.x / PIXEL_M)), cy = static_cast<int>(std::floor(nd.z / PIXEL_M));
            const int r = static_cast<int>(std::ceil(2.f * reach));
            for (int y = std::max(cy - r, y0); y <= std::min(cy + r, y1 - 1); ++y) {
                const int dy = y - cy;
                for (int dx = -r; dx <= r; ++dx) {
                    const float d2 = static_cast<float>(dx * dx + dy * dy) / (reach * reach);
                    if (d2 > 4.f) continue;
                    float& v = near[pix(wrap_px(cx + dx), y)];
                    if (v < pull) v = std::max(v, pull * std::exp(-d2)); // a pixel already as near as this river's pull keeps its nearness
                }
            }
        }
    });

    // within each location its own pixels, ranked, take normal scores: the land use a location's
    // people make is only moved about inside it, never to its neighbours. Height counts in metres,
    // so on flat land the rivers lead
    const std::uint32_t L = geo_.location_count();
    std::vector<std::uint32_t> start(L + 1, 0);
    for (std::size_t i = 0; i < dem_.size(); ++i) ++start[geo_.pixel_location[i] + 1];
    for (std::uint32_t l = 0; l < L; ++l) start[l + 1] += start[l];
    std::vector<std::uint32_t> order(dem_.size()), fill(start.begin(), start.end() - 1);
    for (std::size_t i = 0; i < dem_.size(); ++i) order[fill[geo_.pixel_location[i]]++] = static_cast<std::uint32_t>(i);
    landform_.assign(dem_.size(), 0);
    parallel_ranges(static_cast<int>(L), [&](int l0, int l1) {
        std::vector<std::pair<float, std::uint32_t>> ranked;
        for (std::uint32_t l = static_cast<std::uint32_t>(l0); l < static_cast<std::uint32_t>(l1); ++l) {
            if (!geo_.is_land(l)) continue;
            ranked.clear();
            for (std::uint32_t k = start[l]; k < start[l + 1]; ++k) ranked.emplace_back(above_at(order[k]) / LANDFORM_RELIEF - RIVER_PULL * near[order[k]], order[k]);
            std::sort(ranked.begin(), ranked.end());
            const float n = static_cast<float>(ranked.size());
            for (std::size_t k = 0; k < ranked.size(); ++k)
                landform_[ranked[k].second] = static_cast<std::int8_t>(std::clamp(normal_quantile((static_cast<float>(k) + 0.5f) / n) * LANDFORM_SCALE, -127.f, 127.f));
        }
    });
}

void Planet::build_drainage(const std::vector<std::uint8_t>& lines) {
    const std::size_t n = static_cast<std::size_t>(W_) * H_;
    std::vector<std::uint8_t> water(n);
    for (std::size_t i = 0; i < n; ++i) water[i] = geo_.kind[geo_.pixel_location[i]] == map::LocationKind::Sea;
    auto on_line = [&](std::size_t i) { return lines[i] != 0 && !water[i]; };
    // each line's lowest end, where it joins the river or water it runs into
    std::vector<std::uint8_t> lowest(n, 0); // 1 a line pixel seen, 2 its line's lowest end
    {
        std::vector<std::size_t> part;
        for (std::size_t s = 0; s < n; ++s) {
            if (!on_line(s) || lowest[s]) continue;
            part.assign(1, s);
            lowest[s] = 1;
            std::size_t low = n;
            for (std::size_t k = 0; k < part.size(); ++k) {
                const std::size_t i = part[k];
                const int x = static_cast<int>(i % static_cast<std::size_t>(W_)), y = static_cast<int>(i / static_cast<std::size_t>(W_));
                int same = 0;
                for (int d = 0; d < 8; ++d) {
                    if (y + DY8[d] < 0 || y + DY8[d] >= H_) continue;
                    const std::size_t q = pix(wrap_px(x + DX8[d]), y + DY8[d]);
                    if (!on_line(q) || lines[q] != lines[i]) continue;
                    ++same;
                    if (!lowest[q]) {
                        lowest[q] = 1;
                        part.push_back(q);
                    }
                }
                if (same <= 1 && (low == n || dem_[i] < dem_[low])) low = i;
            }
            if (low < n) lowest[low] = 2;
        }
    }
    // a real river's line floods at the level it is reached at along itself or at its lowest end,
    // whatever its height, so it keeps to its valley even through a gorge narrower than a pixel.
    // Entering it anywhere else costs its height, less a valley's depth, so two rivers whose lines
    // touch at their sources don't drain one another over the pass between them
    auto level_at = [&](std::size_t j, std::size_t from, float level) {
        if (!on_line(j)) return std::max(dem_[j], level);
        if (lowest[j] == 2 || (on_line(from) && lines[from] == lines[j])) return level;
        return std::max(dem_[j] - LINE_CARVE, level);
    };
    // priority flood from the shores: every land pixel drains to the pixel that flooded it
    std::vector<float> filled(n, 0.f);
    std::vector<int> down(n, -2);   // -2 unvisited, -1 water
    struct Item {
        float h;
        float tie;
        std::uint32_t seq;
        std::uint32_t i;
        bool operator>(const Item& o) const { return h > o.h || (h == o.h && (tie > o.tie || (tie == o.tie && seq > o.seq))); }
    };
    // The flood's levels never fall, so items wait unsorted in buckets by the highest bit in which their
    // level differs from the one being flooded, and only those at that level are kept as a heap. They
    // come out in the order one heap of them all would give
    struct Queue {
        std::array<std::vector<Item>, 33> wait;
        std::vector<Item> now;
        std::uint32_t level = 0;
        std::size_t size = 0;
        static std::uint32_t key(float h) { // ordered as the floats are, with -0 as 0
            const float z = h == 0.f ? 0.f : h;
            std::uint32_t u;
            std::memcpy(&u, &z, sizeof u);
            return u & 0x80000000U ? ~u : u | 0x80000000U;
        }
        static int bucket(std::uint32_t d) {
            int b = 0;
            for (int s = 16; s > 0; s >>= 1)
                if (d >> s) {
                    b += s;
                    d >>= s;
                }
            return b + static_cast<int>(d);
        }
        void push(const Item& it) {
            const std::uint32_t k = key(it.h);
            if (k == level) {
                now.push_back(it);
                std::push_heap(now.begin(), now.end(), std::greater<Item>());
            } else {
                wait[static_cast<std::size_t>(bucket(k ^ level))].push_back(it);
            }
            ++size;
        }
        Item pop() {
            if (now.empty()) {
                std::size_t b = 1;
                while (wait[b].empty()) ++b;
                level = ~0U;
                for (const Item& it : wait[b]) level = std::min(level, key(it.h));
                for (const Item& it : wait[b]) {
                    const std::uint32_t k = key(it.h);
                    if (k == level) now.push_back(it);
                    else wait[static_cast<std::size_t>(bucket(k ^ level))].push_back(it);
                }
                wait[b].clear();
                std::make_heap(now.begin(), now.end(), std::greater<Item>());
            }
            std::pop_heap(now.begin(), now.end(), std::greater<Item>());
            const Item it = now.back();
            now.pop_back();
            --size;
            return it;
        }
    };
    // flats flood in the order of smooth noise, so rivers wander across them instead of running down
    // the straight rays of a breadth-first flood
    auto tie = [&](std::size_t i) {
        const int x = static_cast<int>(i % static_cast<std::size_t>(W_)), y = static_cast<int>(i / static_cast<std::size_t>(W_));
        float s = 0.f;
        for (int o = 0; o < 2; ++o) {
            const int cells = std::max(1, W_ / (FLAT_WANDER_PX >> o)); // a whole number of cells, so it wraps east-west
            const float u = static_cast<float>(x) * static_cast<float>(cells) / static_cast<float>(W_), v = static_cast<float>(y) * static_cast<float>(cells) / static_cast<float>(W_);
            const int iu = static_cast<int>(u), iv = static_cast<int>(v);
            s += noise::gradient_cell(iu, iv, (iu + 1) % cells, iv + 1, u - static_cast<float>(iu), v - static_cast<float>(iv), SALT_TERRAIN + 8U + static_cast<std::uint32_t>(o)) / static_cast<float>(1 << o);
        }
        return s;
    };
    Queue open;
    std::uint32_t seq = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!water[i]) continue;
        down[i] = -1;
    }
    for (int y = 0; y < H_; ++y) {
        for (int x = 0; x < W_; ++x) {
            const std::size_t i = pix(x, y);
            if (down[i] != -1) continue;
            for (int k = 0; k < 8; ++k) {
                const int ny = y + DY8[k];
                if (ny < 0 || ny >= H_) continue;
                const std::size_t j = pix(wrap_px(x + DX8[k]), ny);
                if (down[j] != -2) continue;
                const float level = water_levels_[wl_index_[i]];
                if (on_line(j) && dem_[j] < level) continue; // a river passing below a lake doesn't flow up into it
                filled[j] = on_line(j) ? level : std::max(dem_[j], level);
                open.push({ filled[j], tie(j), seq++, static_cast<std::uint32_t>(j) });
                down[j] = -1000 - (k + 4) % 8; // drains into the water this way
            }
        }
    }
    while (open.size > 0) {
        const Item it = open.pop();
        const int x = static_cast<int>(it.i % static_cast<std::uint32_t>(W_)), y = static_cast<int>(it.i / static_cast<std::uint32_t>(W_));
        for (int k = 0; k < 8; ++k) {
            const int ny = y + DY8[k];
            if (ny < 0 || ny >= H_) continue;
            const std::size_t j = pix(wrap_px(x + DX8[k]), ny);
            if (down[j] != -2) continue;
            down[j] = static_cast<int>(it.i);
            filled[j] = level_at(j, it.i, filled[it.i]);
            open.push({ filled[j], tie(j), seq++, static_cast<std::uint32_t>(j) });
        }
    }

    // distributaries. Where a line reaches water at both ends, or leaves another line and runs to water,
    // the flood drained it in two parts, meeting at a divide between two neighbouring line pixels that
    // reach different mouths. A branch leaves the river it touches there, if its mouth is lower
    std::unordered_map<std::uint32_t, std::uint32_t> split_of; // branch head pixel -> the pixel it leaves
    auto mouth_of = [&](std::size_t i) {
        while (down[i] >= 0) i = static_cast<std::size_t>(down[i]);
        return i;
    };
    auto mouth_level = [&](std::size_t i) {
        const std::size_t m = mouth_of(i);
        const int k = -1000 - down[m];
        const int x = static_cast<int>(m % static_cast<std::size_t>(W_)), y = static_cast<int>(m / static_cast<std::size_t>(W_));
        return water_levels_[wl_index_[pix(wrap_px(x + DX8[k]), y + DY8[k])]];
    };
    auto reaches = [&](std::size_t from, std::size_t to) {
        for (int s = 0; s < 8 && down[from] >= 0; ++s)
            if ((from = static_cast<std::size_t>(down[from])) == to) return true;
        return false;
    };
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> branches;
    std::vector<bool> branched(n); // the keys of branches, so walks over every pixel skip looking each up
    // whether water from `from` reaches `to`, down rivers and the branches already made; a branch that
    // led back to the river it leaves would flow in a circle
    auto downstream = [&](std::size_t from, std::size_t to) {
        std::vector<std::size_t> todo{ from };
        std::unordered_set<std::size_t> seen;
        while (!todo.empty()) {
            std::size_t i = todo.back();
            todo.pop_back();
            for (;;) {
                if (i == to) return true;
                if (!seen.insert(i).second) break;
                if (const auto br = branches.find(static_cast<std::uint32_t>(i)); br != branches.end())
                    for (const std::uint32_t h : br->second) todo.push_back(h);
                if (down[i] < 0) break;
                i = static_cast<std::size_t>(down[i]);
            }
        }
        return false;
    };
    auto add_branch = [&](std::size_t head, std::size_t from) {
        split_of[static_cast<std::uint32_t>(head)] = static_cast<std::uint32_t>(from);
        branches[static_cast<std::uint32_t>(from)].push_back(static_cast<std::uint32_t>(head));
        branched[from] = true;
    };
    auto line_end = [&](std::size_t i) {
        const int x = static_cast<int>(i % static_cast<std::size_t>(W_)), y = static_cast<int>(i / static_cast<std::size_t>(W_));
        int same = 0;
        for (int k = 0; k < 8; ++k)
            if (y + DY8[k] >= 0 && y + DY8[k] < H_ && lines[pix(wrap_px(x + DX8[k]), y + DY8[k])] == lines[i]) ++same;
        return same <= 1;
    };
    // upstream first: every pixel after all that flows into it, a branch after the pixel it leaves
    std::vector<std::uint32_t> order;
    auto sort_upstream_first = [&]() {
        branches.clear();
        for (const auto& [head, from] : split_of) branches[from].push_back(head);
        for (auto& [from, heads] : branches) std::sort(heads.begin(), heads.end());
        std::vector<std::uint8_t> inflows(n, 0);
        for (std::size_t i = 0; i < n; ++i)
            if (down[i] >= 0) ++inflows[static_cast<std::size_t>(down[i])];
        for (const auto& [head, from] : split_of) ++inflows[head];
        order.clear();
        order.reserve(n);
        for (std::size_t i = 0; i < n; ++i)
            if ((down[i] >= 0 || down[i] <= -1000) && inflows[i] == 0) order.push_back(static_cast<std::uint32_t>(i));
        auto release = [&](std::size_t j) {
            if (--inflows[j] == 0) order.push_back(static_cast<std::uint32_t>(j));
        };
        for (std::size_t k = 0; k < order.size(); ++k) {
            const std::uint32_t i = order[k];
            if (down[i] >= 0) release(static_cast<std::size_t>(down[i]));
            if (branched[i])
                for (const std::uint32_t h : branches.at(i)) release(h);
        }
    };
    // drainage area weighted by runoff, so deserts add nothing to the rivers that cross them; a river
    // shares its water evenly with the branches that leave it
    const float px_km2 = static_cast<float>(PIXEL_M * PIXEL_M * 1e-6);
    std::vector<float> acc(n);
    auto accumulate = [&]() {
        std::fill(acc.begin(), acc.end(), 0.f);
        for (const std::uint32_t i : order) {
            acc[i] += px_km2 * smoothstep(0.12f, 0.8f, static_cast<float>(moist_[i]) / 100.f);
            const std::vector<std::uint32_t>* heads = branched[i] ? &branches.at(i) : nullptr;
            const float share = heads ? acc[i] / static_cast<float>(heads->size() + 1) : acc[i];
            if (down[i] >= 0) acc[static_cast<std::size_t>(down[i])] += share;
            if (heads)
                for (const std::uint32_t h : *heads) acc[h] += share;
        }
    };
    sort_upstream_first();
    accumulate();
    // where the part of a line draining from i stops being its own: the pixel it runs into another
    // line at, or where a river joins it with far more water than it carries, and the pixel before
    // (the branch head); none if it reaches water or leaves the lines first
    auto leaves = [&](std::size_t i, std::size_t& head) -> std::int64_t {
        while (down[i] >= 0) {
            const std::size_t d = static_cast<std::size_t>(down[i]);
            const int x = static_cast<int>(d % static_cast<std::size_t>(W_)), y = static_cast<int>(d / static_cast<std::size_t>(W_));
            float joining = 0.f;
            for (int k = 0; k < 8; ++k) {
                if (y + DY8[k] < 0 || y + DY8[k] >= H_) continue;
                const std::size_t q = pix(wrap_px(x + DX8[k]), y + DY8[k]);
                if (q != i && on_line(q) && down[q] == static_cast<int>(d)) joining += acc[q];
            }
            if (lines[d] != lines[i] || joining >= BRANCH_SOURCE * acc[i]) {
                head = i;
                return on_line(d) ? static_cast<std::int64_t>(d) : -1;
            }
            i = d;
        }
        return -1;
    };
    // every divide, once
    std::vector<std::pair<std::uint32_t, std::uint32_t>> divides;
    static constexpr int FORWARD[4][2] = { { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };
    for (int y = 0; y < H_; ++y) {
        for (int x = 0; x < W_; ++x) {
            const std::size_t a = pix(x, y);
            if (!on_line(a) || down[a] < 0) continue;
            for (const auto& f : FORWARD) {
                if (y + f[1] >= H_) continue;
                const std::size_t b = pix(wrap_px(x + f[0]), y + f[1]);
                if (!on_line(b) || down[b] < 0 || reaches(a, b) || reaches(b, a) || mouth_of(a) == mouth_of(b)) continue;
                divides.emplace_back(static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b));
            }
        }
    }
    // within one line: the part that runs back into another river is turned round to run on to the
    // line's own mouth, from the river it leaves (the higher, if both parts leave one)
    for (const auto& [a, b] : divides) {
        if (lines[a] != lines[b] || mouth_of(a) == mouth_of(b)) continue;
        std::size_t ha = 0, hb = 0;
        std::int64_t sa = leaves(a, ha), sb = leaves(b, hb);
        if (sa >= 0 && mouth_level(b) >= dem_[static_cast<std::size_t>(sa)]) sa = -1;
        if (sb >= 0 && mouth_level(a) >= dem_[static_cast<std::size_t>(sb)]) sb = -1;
        if (sa < 0 && sb < 0) continue;
        const bool turn_a = sb < 0 || (sa >= 0 && dem_[static_cast<std::size_t>(sa)] >= dem_[static_cast<std::size_t>(sb)]);
        if (downstream(turn_a ? b : a, static_cast<std::size_t>(turn_a ? sa : sb))) continue;
        std::size_t p = turn_a ? a : b;
        int prev = static_cast<int>(turn_a ? b : a);
        const std::size_t head = turn_a ? ha : hb;
        for (;;) {
            const int next = down[p];
            down[p] = prev;
            if (p == head) break;
            prev = static_cast<int>(p);
            p = static_cast<std::size_t>(next);
        }
        add_branch(head, static_cast<std::size_t>(turn_a ? sa : sb));
    }

    sort_upstream_first();
    accumulate();
    // between two lines: the upstream end of a line running on its own to its mouth leaves the river
    // it touches, if that carries the water and the end is no higher
    auto own_way = [&](std::size_t i) {
        while (down[i] >= 0 && lines[static_cast<std::size_t>(down[i])] == lines[i]) i = static_cast<std::size_t>(down[i]);
        return down[i] < 0;
    };
    const std::size_t before = split_of.size();
    for (const auto& [a, b] : divides) {
        if (lines[a] == lines[b] || mouth_of(a) == mouth_of(b)) continue;
        for (const auto [h, s] : { std::pair{ a, b }, std::pair{ b, a } }) {
            if (split_of.count(h) || !line_end(h) || !own_way(h) || acc[s] < BRANCH_SOURCE * acc[h]) continue;
            if (dem_[h] > dem_[s] + BRANCH_RISE || mouth_level(h) >= dem_[s] || downstream(h, s)) continue;
            add_branch(h, s);
            break;
        }
    }
    if (split_of.size() != before) {
        sort_upstream_first();
        accumulate();
    }
    // a river runs on to its mouth even where sharing its water leaves it below the threshold
    std::vector<std::uint8_t> drawn(n, 0);
    rivers_.clear();
    river_bits_.assign((n + 63) / 64, 0);
    std::vector<std::uint32_t> pixel_of;
    for (const std::uint32_t i : order) {
        if (acc[i] >= RIVER_KM2) drawn[i] = 1;
        if (!drawn[i]) continue;
        if (down[i] >= 0) drawn[static_cast<std::size_t>(down[i])] = 1;
        RiverNode nd;
        const int x = static_cast<int>(i % static_cast<std::uint32_t>(W_)), y = static_cast<int>(i / static_cast<std::uint32_t>(W_));
        const std::uint32_t h = hash2(x, y, SALT_TERRAIN + 7);
        nd.x = (x + 0.5 + 0.5 * (unit(h) - 0.5)) * PIXEL_M;
        nd.z = (y + 0.5 + 0.5 * (unit(rehash(h, 1)) - 0.5)) * PIXEL_M;
        nd.km2 = acc[i];
        nd.width = 0.5f * std::sqrt(acc[i]);
        nd.reach = 0.6f + 0.4f * std::log2(1.f + nd.km2 / 2500.f);
        nd.level = 1e30f;
        river_bits_[i >> 6] |= std::uint64_t{ 1 } << (i & 63U);
        pixel_of.push_back(i);
        rivers_.push_back(nd);
    }
    river_rank_.resize(river_bits_.size());
    std::uint32_t ranked = 0;
    for (std::size_t w = 0; w < river_bits_.size(); ++w) {
        river_rank_[w] = ranked;
        ranked += static_cast<std::uint32_t>(popcount64(river_bits_[w]));
    }
    river_of_rank_.resize(rivers_.size());
    for (std::size_t k = 0; k < pixel_of.size(); ++k) river_of_rank_[river_rank(pixel_of[k])] = static_cast<int>(k);
    // links, mouths and levels: every node comes after its tributaries and the river it leaves, so levels only fall
    for (const std::uint32_t i : order) {
        const int self = river_node(i);
        if (self < 0) continue;
        RiverNode& nd = rivers_[static_cast<std::size_t>(self)];
        const int d = down[i];
        const int x = static_cast<int>(i % static_cast<std::uint32_t>(W_)), y = static_cast<int>(i / static_cast<std::uint32_t>(W_));
        nd.level = std::min(nd.level, macro_height(nd.x, nd.z) - 1.f);
        if (const auto br = branches.find(i); br != branches.end()) {
            for (const std::uint32_t h : br->second) {
                const int head = river_node(h);
                if (head < 0) continue;
                RiverNode& b = rivers_[static_cast<std::size_t>(head)];
                b.split = self;
                b.up = self;
                b.level = std::min(b.level, nd.level);
            }
        }
        if (d >= 0) {
            nd.down = river_node(static_cast<std::size_t>(d));
            RiverNode& next = rivers_[static_cast<std::size_t>(nd.down)];
            next.level = std::min(next.level, nd.level);
            if (next.split < 0 && (next.up < 0 || rivers_[static_cast<std::size_t>(next.up)].km2 < nd.km2)) next.up = self;
        } else {
            const int k = -1000 - d;
            const int mx = wrap_px(x + DX8[k]), my = y + DY8[k];
            nd.mouth_x = (static_cast<double>(x + DX8[k]) + 0.5) * PIXEL_M;
            nd.mouth_z = (my + 0.5) * PIXEL_M;
            nd.mouth_level = water_levels_[wl_index_[pix(mx, my)]];
            nd.level = std::max(nd.level, nd.mouth_level + 0.5f);
        }
    }
}

void Planet::build_places() {
    const std::uint32_t L = geo_.location_count();
    const float px_km2 = static_cast<float>(PIXEL_M * PIXEL_M * 1e-6);
    std::vector<std::vector<std::uint32_t>> pixels(L);
    for (int y = 0; y < H_; ++y)
        for (int x = 0; x < W_; ++x) pixels[geo_.pixel_location[pix(x, y)]].push_back(static_cast<std::uint32_t>(pix(x, y)));

    auto is_water = [&](int x, int y) { return y >= 0 && y < H_ && geo_.kind[geo_.pixel_location[pix(wrap_px(x), y)]] == map::LocationKind::Sea; };
    constexpr std::size_t SHIFT_SAMPLES = 128; // pixels a location's form shifts are solved over, at most
    const float cover = params().forest_cover;
    parallel_ranges(static_cast<int>(L), [&](int l0, int l1) { // each location writes only its own
        std::vector<float> suits, wilds, forms;
        for (std::uint32_t l = static_cast<std::uint32_t>(l0); l < static_cast<std::uint32_t>(l1); ++l) {
            LocationGeo& g = locs_[l];
            const auto& px = pixels[l];
            if (px.empty()) continue;
            const double cx = geo_.centroid_x[l], cy = geo_.centroid_y[l];
            // bounds with x unwrapped around the centroid, so a location across the date line stays whole
            double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
            float suit = 0.f;
            suits.clear();
            wilds.clear();
            forms.clear();
            const std::size_t stride = px.size() / SHIFT_SAMPLES + 1;
            std::size_t k = 0;
            for (const std::uint32_t i : px) {
                const int x = static_cast<int>(i % static_cast<std::uint32_t>(W_)), y = static_cast<int>(i / static_cast<std::uint32_t>(W_));
                double ux = x;
                if (ux - cx > W_ * 0.5) ux -= W_;
                if (cx - ux > W_ * 0.5) ux += W_;
                x0 = std::min(x0, ux);
                x1 = std::max(x1, ux + 1.0);
                y0 = std::min(y0, static_cast<double>(y));
                y1 = std::max(y1, y + 1.0);
                const float T = static_cast<float>(tsea_[i]) / 4.f - 30.f - 0.0065f * std::max(dem_[i], 0.f);
                const float slope = static_cast<float>(amp_[i]) * 8.f / 1500.f;
                const float ai = static_cast<float>(moist_[i]) / 100.f;
                const float si = farm_suitability(slope, T, ai, 0.f, farm_classes(g));
                suit += si;
                if (++k % stride == 0) {
                    suits.push_back(si);
                    wilds.push_back(wild_woods(slope, T + summer_warming(g), ai, 0.f, forest_classes(g)) * cover);
                    forms.push_back(static_cast<float>(landform_[i]) / LANDFORM_SCALE);
                }
            }
            g.bounds = { x0 * PIXEL_M, y0 * PIXEL_M, x1 * PIXEL_M, y1 * PIXEL_M };
            if (geo_.kind[l] == map::LocationKind::Sea) continue;
            g.suit_mean = std::max(0.03f, suit / static_cast<float>(px.size()));
            form_shifts(suits, wilds, forms, g);
            if (!geo_.is_land(l)) continue;
            g.land_km2 = static_cast<float>(px.size()) * px_km2;

            // the seat: near the middle, on the coast for a coastal location, by a river if one passes
            double best = -1e30;
            std::uint32_t pick = px[0];
            bool pick_shore = false;
            for (const std::uint32_t i : px) {
                const int x = static_cast<int>(i % static_cast<std::uint32_t>(W_)), y = static_cast<int>(i / static_cast<std::uint32_t>(W_));
                double ux = x + 0.5;
                if (ux - cx > W_ * 0.5) ux -= W_;
                if (cx - ux > W_ * 0.5) ux += W_;
                const double d2 = (ux - cx) * (ux - cx) + (y + 0.5 - cy) * (y + 0.5 - cy);
                bool shore = false;
                for (int k = 0; k < 8; k += 2) shore = shore || is_water(x + DX8[k], y + DY8[k]);
                double score = -d2 / std::max(1.0, static_cast<double>(px.size())) * 3.0;
                if (g.coastal && shore) score += 2.0;
                if (river_node(i) >= 0) score += 1.0;
                score -= static_cast<double>(amp_[i]) * 8.0 / 400.0;
                score += unit(hash_u32(i)) * 0.3;
                if (score > best) {
                    best = score;
                    pick = i;
                    pick_shore = shore;
                }
            }
            const int sx = static_cast<int>(pick % static_cast<std::uint32_t>(W_)), sy = static_cast<int>(pick / static_cast<std::uint32_t>(W_));
            double x = (sx + 0.5) * PIXEL_M, z = (sy + 0.5) * PIXEL_M;
            const std::uint32_t h = hash2(sx, sy, SALT_VILLAGE + 11);
            x += (unit(h) - 0.5) * 0.4 * PIXEL_M;
            z += (unit(rehash(h, 1)) - 0.5) * 0.4 * PIXEL_M;
            if (g.coastal && pick_shore) {
                // walk towards the water until the fine coastline, then step back inland
                double dx = 0.0, dz = 0.0;
                for (int k = 0; k < 8; ++k)
                    if (is_water(sx + DX8[k], sy + DY8[k])) {
                        dx += DX8[k];
                        dz += DY8[k];
                    }
                const double len = std::hypot(dx, dz);
                if (len > 0.0) {
                    dx /= len;
                    dz /= len;
                    double t = 0.0;
                    const double step = 150.0;
                    while (t < 1.5 * PIXEL_M && coast_distance(x + dx * t, z + dz * t, 64.0, params_.coast_wander) > 0.f) t += step;
                    if (t < 1.5 * PIXEL_M) {
                        g.port = true;
                        g.port_angle = static_cast<float>(std::atan2(dz, dx));
                        const double back = 450.0;
                        x += dx * (t - back);
                        z += dz * (t - back);
                        g.port_dx = static_cast<float>(dx * (back - step * 0.5));
                        g.port_dz = static_cast<float>(dz * (back - step * 0.5));
                    }
                }
            }
            g.seat_x = wrap_x(x);
            g.seat_z = std::clamp(z, 0.0, depth_m() - 1.0);
            g.has_seat = coast_distance(g.seat_x, g.seat_z, 64.0, params_.coast_wander) > 0.f;
        }
    });
    const int bins_x = W_ / 16;
    for (std::uint32_t l = 0; l < L; ++l) {
        const LocationGeo& g = locs_[l];
        if (!g.has_seat) continue;
        const int bx = static_cast<int>(g.seat_x / PIXEL_M) / 16, bz = static_cast<int>(g.seat_z / PIXEL_M) / 16;
        seat_bins_[static_cast<std::uint32_t>(bz) * 4096U + static_cast<std::uint32_t>(bx)].push_back(l);
        const int bx0 = static_cast<int>(std::floor(g.bounds[0] / PIXEL_M / 16.0)), bx1 = static_cast<int>(std::floor((g.bounds[2] - 1.0) / PIXEL_M / 16.0));
        const int bz0 = static_cast<int>(g.bounds[1] / PIXEL_M) / 16, bz1 = static_cast<int>((g.bounds[3] - 1.0) / PIXEL_M) / 16;
        for (int bz = bz0; bz <= bz1; ++bz)
            for (int bx = bx0; bx <= bx1; ++bx) bound_bins_[static_cast<std::uint32_t>(bz) * 4096U + static_cast<std::uint32_t>(((bx % bins_x) + bins_x) % bins_x)].push_back(l);
    }

    // trunk roads cross each land border once, where the two seats are closest through it
    struct Best {
        double score = 1e30;
        int pa = -1, pb = -1;
    };
    std::unordered_map<std::uint64_t, Best> best;
    for (int y = 0; y < H_; ++y) {
        for (int x = 0; x < W_; ++x) {
            const map::LocationID a = geo_.pixel_location[pix(x, y)];
            if (!geo_.is_land(a) || !locs_[a].has_seat) continue;
            for (int k = 0; k < 4; k += 2) { // east and south neighbours: each border pixel pair once
                const int nx = wrap_px(x + DX8[k]), ny = y + DY8[k];
                if (ny >= H_) continue;
                const map::LocationID b = geo_.pixel_location[pix(nx, ny)];
                if (a == b || !geo_.is_land(b) || !locs_[b].has_seat) continue;
                const map::LocationID lo = std::min(a, b), hi = std::max(a, b);
                const int plo = static_cast<int>(lo == a ? pix(x, y) : pix(nx, ny)), phi = static_cast<int>(lo == a ? pix(nx, ny) : pix(x, y));
                auto dist = [&](int p, std::uint32_t l) {
                    const double px = (p % W_ + 0.5) * PIXEL_M, pz = (p / W_ + 0.5) * PIXEL_M;
                    double dx = std::fabs(px - locs_[l].seat_x);
                    dx = std::min(dx, width_m() - dx);
                    return std::hypot(dx, pz - locs_[l].seat_z);
                };
                const double s = dist(plo, lo) + dist(phi, hi) + (amp_[static_cast<std::size_t>(plo)] + amp_[static_cast<std::size_t>(phi)]) * 8.0 * 10.0;
                Best& e = best[(static_cast<std::uint64_t>(lo) << 32) | hi];
                if (s < e.score) e = { s, plo, phi };
            }
        }
    }
    std::vector<std::uint64_t> keys;
    keys.reserve(best.size());
    for (const auto& kv : best) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    edges_.clear();
    loc_edges_.assign(L, {});
    for (const std::uint64_t key : keys) {
        const Best& e = best[key];
        TrunkEdge te;
        te.a = static_cast<std::uint32_t>(key >> 32);
        te.b = static_cast<std::uint32_t>(key & 0xffffffffU);
        te.pa = e.pa;
        te.pb = e.pb;
        // the crossing: on the shared pixel edge, slid along it by a hash
        const int ax = e.pa % W_, ay = e.pa / W_, bx = e.pb % W_, by = e.pb / W_;
        double mx = (ax + 0.5) * PIXEL_M, mz = (ay + 0.5) * PIXEL_M;
        double ex = (bx + 0.5) * PIXEL_M, ez = (by + 0.5) * PIXEL_M;
        if (ex - mx > width_m() * 0.5) ex -= width_m();
        if (mx - ex > width_m() * 0.5) ex += width_m();
        const double slide = (unit(hash2(e.pa, e.pb, SALT_ROUTE)) - 0.5) * 0.6 * PIXEL_M;
        te.x = wrap_x((mx + ex) * 0.5 + (ez - mz) / PIXEL_M * slide);
        te.z = (mz + ez) * 0.5 + (ex - mx) / PIXEL_M * slide;
        loc_edges_[te.a].push_back(static_cast<int>(edges_.size()));
        loc_edges_[te.b].push_back(static_cast<int>(edges_.size()));
        edges_.push_back(te);
    }
}

void Planet::mock_state() {
    // people per km2 by climate, then vegetation and topography: a stand-in until the sim supplies them
    static constexpr float CLIMATE_DENSITY[6] = { 0.f, 30.f, 6.f, 40.f, 22.f, 1.2f };
    static constexpr float VEG_DENSITY[VEG_COUNT] = { 1.f, 0.15f, 0.5f, 1.2f, 1.2f, 0.8f, 0.8f, 0.35f };
    static constexpr float TOPO_DENSITY[6] = { 1.f, 0.2f, 1.f, 0.7f, 0.35f, 0.4f };
    static constexpr float IRRIGATED_DENSITY = 40.f; // lush land in a dry climate is irrigated, and as crowded as any farmland
    for (std::uint32_t l = 0; l < geo_.location_count(); ++l) {
        WorldState::Location& s = state_[l];
        const LocationGeo& g = locs_[l];
        if (!geo_.is_land(l)) {
            s.population = 0.f;
            continue;
        }
        const std::uint32_t h = hash_u32(l * 2654435761U + 17U);
        const float climate = g.climate == CL_ARID && g.vegetation == VEG_LUSH ? IRRIGATED_DENSITY : CLIMATE_DENSITY[g.climate];
        float density = climate * VEG_DENSITY[g.vegetation] * TOPO_DENSITY[g.topography];
        if (g.coastal) density *= 1.25f;
        density *= 0.55f + 0.9f * unit(h);
        s.population = std::round(density * g.land_km2);
        s.agriculture = 0.3f + 0.4f * unit(rehash(h, 1));
        s.forestry = 0.45f + 0.4f * unit(rehash(h, 2));
        s.infrastructure = 0.2f + 0.4f * unit(rehash(h, 3));
        s.industry = 0.f;
        s.wealth = 0.25f + 0.4f * unit(rehash(h, 4));
    }
}

void Planet::build_bounds() {
    bound_w_ = (W_ + BOUND_BLOCK - 1) / BOUND_BLOCK;
    bound_h_ = (H_ + BOUND_BLOCK - 1) / BOUND_BLOCK;
    bound_dem_.assign(static_cast<std::size_t>(bound_w_) * bound_h_, 0.f);
    bound_amp_.assign(bound_dem_.size(), 0.f);
    for (int y = 0; y < H_; ++y) {
        for (int x = 0; x < W_; ++x) {
            const std::size_t c = static_cast<std::size_t>(y / BOUND_BLOCK) * bound_w_ + static_cast<std::size_t>(x / BOUND_BLOCK);
            bound_dem_[c] = std::max(bound_dem_[c], dem_[pix(x, y)]);
            bound_amp_[c] = std::max(bound_amp_[c], static_cast<float>(amp_[pix(x, y)]) * 8.f);
        }
    }
}

float Planet::height_bound(double x0, double z0, double x1, double z1) const {
    const double cell = BOUND_BLOCK * PIXEL_M;
    // a cell's ground reaches into its neighbours by the bilinear macro height, so take one more around
    const int j0 = std::clamp(static_cast<int>(std::floor(z0 / cell)) - 1, 0, bound_h_ - 1);
    const int j1 = std::clamp(static_cast<int>(std::floor(z1 / cell)) + 1, 0, bound_h_ - 1);
    int i0 = static_cast<int>(std::floor(x0 / cell)) - 1, i1 = static_cast<int>(std::floor(x1 / cell)) + 1;
    if (i1 - i0 >= bound_w_) {
        i0 = 0;
        i1 = bound_w_ - 1;
    }
    float dem = 0.f, amp = 0.f;
    for (int j = j0; j <= j1; ++j) {
        for (int i = i0; i <= i1; ++i) {
            const std::size_t c = static_cast<std::size_t>(j) * bound_w_ + static_cast<std::size_t>(((i % bound_w_) + bound_w_) % bound_w_);
            dem = std::max(dem, bound_dem_[c]);
            amp = std::max(amp, bound_amp_[c]);
        }
    }
    // terrain_detail adds at most this many amplitudes
    constexpr float DETAIL_REACH = 1.6f;
    return dem + DETAIL_REACH * amp * params().detail;
}

std::uint32_t Planet::find_location(const std::string& name) const {
    for (std::uint32_t l = 0; l < locs_.size(); ++l)
        if (locs_[l].name == name) return l;
    return map::INVALID_LOCATION_ID;
}

WorldState::Location Planet::state(std::uint32_t id) const {
    std::shared_lock lock(state_mutex_);
    return id < state_.size() ? state_[id] : WorldState::Location{};
}

Planet::StateReach Planet::set_state(std::uint32_t id, const WorldState::Location& s) {
    if (id >= state_.size()) return {};
    const Params p = params();
    const float era_now = era();
    // a road's class, railway and the zooms it is drawn at hang on both its ends, so a change can redraw a
    // neighbour's half and seat
    std::vector<std::uint32_t> neighbours;
    {
        std::unique_lock lock(state_mutex_);
        const std::vector<int>& edges = loc_edges_[id];
        auto road = [&](int e) { return std::make_tuple(edge_kind_locked(e, era_now), edge_rail_locked(e, era_now, p), last_symbol_level(edge_townspeople_locked(e), p.town_people)); };
        std::vector<std::tuple<int, bool, int>> before;
        for (const int e : edges) before.push_back(road(e));
        state_[id] = s;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            if (road(edges[i]) == before[i]) continue;
            const TrunkEdge& e = edges_[static_cast<std::size_t>(edges[i])];
            neighbours.push_back(e.a == id ? e.b : e.a);
        }
    }
    std::sort(neighbours.begin(), neighbours.end());
    neighbours.erase(std::unique(neighbours.begin(), neighbours.end()), neighbours.end());
    // the location's pixels, as runs merged down the rows they repeat in, and its seat, which a port
    // may have walked out of them
    auto cover = [&](std::uint32_t l, std::vector<std::array<double, 4>>& rects) {
        const LocationGeo& g = locs_[l];
        if (g.has_seat) rects.push_back({ g.seat_x, g.seat_z, g.seat_x + 1.0, g.seat_z + 1.0 });
        const int x0 = static_cast<int>(std::floor(g.bounds[0] / PIXEL_M)), x1 = static_cast<int>(std::ceil(g.bounds[2] / PIXEL_M));
        const int y0 = static_cast<int>(std::floor(g.bounds[1] / PIXEL_M)), y1 = static_cast<int>(std::ceil(g.bounds[3] / PIXEL_M));
        std::vector<std::pair<int, int>> prev, runs;
        std::vector<std::size_t> prev_rect, rect_of;
        for (int y = y0; y < y1; ++y) {
            runs.clear();
            for (int x = x0; x < x1; ++x) {
                if (geo_.pixel_location[pix(wrap_px(x), y)] != l) continue;
                if (!runs.empty() && runs.back().second == x) runs.back().second = x + 1;
                else runs.push_back({ x, x + 1 });
            }
            rect_of.assign(runs.size(), 0);
            for (std::size_t i = 0; i < runs.size(); ++i) {
                const auto same = std::find(prev.begin(), prev.end(), runs[i]);
                if (same != prev.end()) {
                    rect_of[i] = prev_rect[static_cast<std::size_t>(same - prev.begin())];
                    rects[rect_of[i]][3] = (y + 1) * PIXEL_M;
                } else {
                    rect_of[i] = rects.size();
                    rects.push_back({ runs[i].first * PIXEL_M, y * PIXEL_M, runs[i].second * PIXEL_M, (y + 1) * PIXEL_M });
                }
            }
            std::swap(prev, runs);
            std::swap(prev_rect, rect_of);
        }
    };
    StateReach reach;
    cover(id, reach.land);
    // whole neighbours, not the roads' own boxes: routing a road's new class here would stall the caller
    for (const std::uint32_t l : neighbours) cover(l, reach.roads);
    invalidate(reach.land, false);  // pages draw no roads
    return reach;
}

float Planet::era() const {
    std::shared_lock lock(state_mutex_);
    return era_;
}

void Planet::set_era(float e) {
    {
        std::unique_lock lock(state_mutex_);
        era_ = e;
    }
    invalidate({ { -1e30, -1e30, 1e30, 1e30 } }, false);
}

Params Planet::params() const {
    std::shared_lock lock(state_mutex_);
    return params_;
}

void Planet::set_params(const Params& p) {
    {
        std::unique_lock lock(state_mutex_);
        params_ = p;
    }
    params_version_.fetch_add(1);
    invalidate({ { -1e30, -1e30, 1e30, 1e30 } }, true);
    {
        std::lock_guard lock(route_mutex_);
        routes_.clear();
    }
}

}
