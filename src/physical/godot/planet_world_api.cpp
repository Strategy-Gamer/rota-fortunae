#include "planet_world_api.h"

#include "convert.h"

#include <godot_cpp/core/error_macros.hpp>

#include <cstring>

namespace godot {

namespace pl = rota::physical::planet;

namespace {

// Studio sliders: what each changes, and where it lives in Params.
struct ParamDef {
    const char* key;
    const char* studio;
    const char* label;
    float min, max, step;
    float& (*ref)(pl::Params&);
};

#define RF_PARAM(key, studio, label, mn, mx, st, field) { key, studio, label, mn, mx, st, [](pl::Params& p) -> float& { return p.field; } }
const ParamDef PARAMS[] = {
    RF_PARAM("detail", "Terrain", "Relief finer than the map", 0.f, 2.f, 0.05f, detail),
    RF_PARAM("ridge_sharpness", "Terrain", "Ridges", 0.f, 1.f, 0.05f, ridge_sharpness),
    RF_PARAM("coast_wander", "Terrain", "Coasts stray from the map (px)", 0.f, 0.6f, 0.02f, coast_wander),
    RF_PARAM("valley_width", "Terrain", "Valley width (m)", 200.f, 3000.f, 10.f, valley_width),
    RF_PARAM("carve_depth", "Terrain", "River channel depth (m)", 0.f, 30.f, 0.5f, carve_depth),
    RF_PARAM("forest_cover", "Vegetation", "Natural forest", 0.f, 2.f, 0.05f, forest_cover),
    RF_PARAM("tree_spacing", "Vegetation", "Tree spacing (m)", 4.f, 20.f, 0.5f, scatter.tree_spacing),
    RF_PARAM("tree_size", "Vegetation", "Tree size", 0.4f, 2.5f, 0.05f, scatter.tree_size),
    RF_PARAM("lone_trees", "Vegetation", "Lone trees in open country", 0.f, 0.25f, 0.005f, scatter.lone_trees),
    RF_PARAM("shrubs", "Vegetation", "Undergrowth and scrub", 0.f, 1.f, 0.05f, scatter.shrubs),
    RF_PARAM("village_spacing", "Settlement", "Village sites every (m)", 1200.f, 6000.f, 50.f, human.village_spacing),
    RF_PARAM("people_per_village", "Settlement", "People per village", 80.f, 2000.f, 10.f, human.people_per_village),
    RF_PARAM("house_spacing", "Settlement", "House spacing (m)", 8.f, 30.f, 0.5f, human.house_spacing),
    RF_PARAM("people_per_house", "Settlement", "People per house", 2.f, 20.f, 0.5f, human.people_per_house),
    RF_PARAM("town_people", "Settlement", "Towns on the map from (people, closest zoom)", 200.f, 20000.f, 100.f, town_people),
    RF_PARAM("building_scale", "Settlement", "Building size", 0.5f, 2.f, 0.05f, scatter.building_scale),
    RF_PARAM("garden_trees", "Settlement", "Trees among the houses", 0.f, 1.f, 0.05f, human.garden_trees),
    RF_PARAM("hectares_per_person", "Agriculture", "Farmland per person (ha)", 0.1f, 2.f, 0.05f, human.hectares_per_person),
    RF_PARAM("pasture_per_person", "Agriculture", "Grazing per person (ha)", 0.f, 2.f, 0.05f, human.pasture_per_person),
    RF_PARAM("field_size", "Agriculture", "Field size", 0.3f, 3.f, 0.05f, human.field_size),
    RF_PARAM("field_tone", "Agriculture", "Field colour strength", 0.f, 1.f, 0.05f, field_tone),
    RF_PARAM("hedgerows", "Agriculture", "Trees along field edges", 0.f, 1.f, 0.05f, human.hedgerows),
    RF_PARAM("orchard_spacing", "Agriculture", "Orchard rows (m)", 4.f, 14.f, 0.5f, scatter.orchard_spacing),
    RF_PARAM("rail_era", "Infrastructure", "Railways from era", 1.f, 5.f, 0.1f, rail_era),
    RF_PARAM("rail_min_population", "Infrastructure", "Railway towns from (people)", 500.f, 50000.f, 100.f, rail_min_population),
};
#undef RF_PARAM

const ParamDef* find_param(const String& key) {
    const CharString k = key.utf8();
    for (const ParamDef& d : PARAMS)
        if (std::strcmp(d.key, k.get_data()) == 0) return &d;
    return nullptr;
}

PackedByteArray bytes_of(const void* data, std::size_t n) {
    PackedByteArray b;
    b.resize(static_cast<int64_t>(n));
    if (n) std::memcpy(b.ptrw(), data, n);
    return b;
}

std::uint16_t float_to_half(float f) {
    if (f > 65504.f) f = 65504.f;
    else if (f < -65504.f) f = -65504.f;
    std::uint32_t x;
    std::memcpy(&x, &f, 4);
    const std::uint32_t sign = (x >> 16) & 0x8000U;
    const std::int32_t exp = static_cast<std::int32_t>((x >> 23) & 0xFFU) - 127 + 15;
    std::uint32_t mant = x & 0x7FFFFFU;
    if (exp <= 0) {
        if (exp < -10) return static_cast<std::uint16_t>(sign);
        mant |= 0x800000U;
        const std::uint32_t shift = static_cast<std::uint32_t>(14 - exp);
        return static_cast<std::uint16_t>(sign | ((mant + (1U << (shift - 1)) - 1U + ((mant >> shift) & 1U)) >> shift));
    }
    if (exp >= 31) return static_cast<std::uint16_t>(sign | 0x7BFFU);
    const std::uint32_t half = sign | (static_cast<std::uint32_t>(exp) << 10) | (mant >> 13);
    const std::uint32_t round = mant & 0x1FFFU;
    return static_cast<std::uint16_t>(half + (round > 0x1000U || (round == 0x1000U && (half & 1U)) ? 1U : 0U));
}

// Packs (h, wl - h, gx, gz) into RGBA16F; open-water texels >3 texels from land set gx=1000 so the
// terrain shader skips surf taps across open ocean.
PackedByteArray pack_hw_half(const std::vector<float>& hw, float texel_m) {
    constexpr int S = pl::PAGE_SIDE;
    constexpr int N = pl::PAGE_TEXELS;
    std::array<std::uint8_t, N> land{};
    bool any_land = false;
    for (int k = 0; k < N; ++k) {
        if (hw[static_cast<std::size_t>(k) * 2] >= hw[static_cast<std::size_t>(k) * 2 + 1]) {
            land[static_cast<std::size_t>(k)] = 1;
            any_land = true;
        }
    }
    PackedByteArray out;
    out.resize(static_cast<int64_t>(N) * 8);
    auto* dst = reinterpret_cast<std::uint16_t*>(out.ptrw());
    const std::uint16_t SENTINEL = float_to_half(1000.f);
    if (!any_land) {
        for (int k = 0; k < N; ++k) {
            const float h = hw[static_cast<std::size_t>(k) * 2];
            const float wl = hw[static_cast<std::size_t>(k) * 2 + 1];
            dst[k * 4] = float_to_half(h);
            dst[k * 4 + 1] = float_to_half(wl - h);
            dst[k * 4 + 2] = SENTINEL;
            dst[k * 4 + 3] = 0;
        }
        return out;
    }
    // separable radius-3 dilation of land texels so every pixel within 2 texels of land keeps real gradients
    std::array<std::uint8_t, N> tmp{};
    for (int j = 0; j < S; ++j) {
        const int row = j * S;
        for (int i = 0; i < S; ++i) {
            const int i0 = i > 3 ? i - 3 : 0, i1 = i + 3 < S ? i + 3 : S - 1;
            std::uint8_t v = 0;
            for (int u = i0; u <= i1; ++u) v |= land[static_cast<std::size_t>(row + u)];
            tmp[static_cast<std::size_t>(row + i)] = v;
        }
    }
    std::array<std::uint8_t, N> near_land{};
    for (int j = 0; j < S; ++j) {
        const int j0 = j > 3 ? j - 3 : 0, j1 = j + 3 < S ? j + 3 : S - 1;
        for (int i = 0; i < S; ++i) {
            std::uint8_t v = 0;
            for (int w = j0; w <= j1; ++w) v |= tmp[static_cast<std::size_t>(w * S + i)];
            near_land[static_cast<std::size_t>(j * S + i)] = v;
        }
    }
    const float inv_t = 1.f / texel_m;
    const float inv_2t = 0.5f * inv_t;
    for (int j = 0; j < S; ++j) {
        const int ju = j > 0 ? j - 1 : 0, jd = j + 1 < S ? j + 1 : S - 1;
        const float inv_dz = (jd - ju) == 2 ? inv_2t : inv_t;
        for (int i = 0; i < S; ++i) {
            const int k = j * S + i;
            const float h = hw[static_cast<std::size_t>(k) * 2];
            const float wl = hw[static_cast<std::size_t>(k) * 2 + 1];
            dst[k * 4] = float_to_half(h);
            dst[k * 4 + 1] = float_to_half(wl - h);
            if (near_land[static_cast<std::size_t>(k)]) {
                const int il = i > 0 ? i - 1 : 0, ir = i + 1 < S ? i + 1 : S - 1;
                const float inv_dx = (ir - il) == 2 ? inv_2t : inv_t;
                const float gx = std::clamp((hw[static_cast<std::size_t>(j * S + ir) * 2] - hw[static_cast<std::size_t>(j * S + il) * 2]) * inv_dx, -100.f, 100.f);
                const float gz = std::clamp((hw[static_cast<std::size_t>(jd * S + i) * 2] - hw[static_cast<std::size_t>(ju * S + i) * 2]) * inv_dz, -100.f, 100.f);
                dst[k * 4 + 2] = float_to_half(gx);
                dst[k * 4 + 3] = float_to_half(gz);
            } else {
                dst[k * 4 + 2] = SENTINEL;
                dst[k * 4 + 3] = 0;
            }
        }
    }
    return out;
}

String to_godot(const std::string& s) { return String::utf8(s.c_str()); }

} // namespace

PlanetWorld::PlanetWorld() : planet_(std::make_unique<pl::Planet>()) {}

String PlanetWorld::load(const PackedByteArray& map_rgb, int width, int height, const String& locations_text, const String& straits_text,
    const PackedByteArray& height_rgb, float height_offset, float height_scale, const String& planet_csv) {
    const int64_t want = static_cast<int64_t>(width) * height * 3;
    if (width <= 0 || height <= 0 || map_rgb.size() != want) return "the location map is not width x height RGB8";
    if (height_rgb.size() != want) return "the height map is not the location map's size";
    std::string error;
    const CharString lt = locations_text.utf8(), st = straits_text.utf8(), pc = planet_csv.utf8();
    if (!planet_->load(map_rgb.ptr(), width, height, lt.get_data(), st.get_data(), height_rgb.ptr(), width, height, height_offset, height_scale, pc.get_data(), &error))
        return to_godot(error);
    return "";
}

Dictionary PlanetWorld::load_timings() const {
    const auto& t = planet_->load_timings();
    Dictionary d;
    d["geography"] = t.geography;
    d["height"] = t.height;
    d["coast"] = t.coast;
    d["climate"] = t.climate;
    d["drainage"] = t.drainage;
    d["places"] = t.places;
    d["total"] = t.total;
    return d;
}

double PlanetWorld::width_m() const { return planet_->width_m(); }
double PlanetWorld::depth_m() const { return planet_->depth_m(); }
double PlanetWorld::equator_z() const { return planet_->equator_z(); }
Vector2i PlanetWorld::map_size() const { return Vector2i(planet_->map_width(), planet_->map_height()); }
int PlanetWorld::page_levels() const { return pl::PAGE_LEVELS; }
int PlanetWorld::page_side() const { return pl::PAGE_SIDE; }
double PlanetWorld::page_size(int level) const { return pl::page_size(level); }
int PlanetWorld::pages_x(int level) const { return planet_->pages_x(level); }
int PlanetWorld::pages_z(int level) const { return planet_->pages_z(level); }
double PlanetWorld::height_at(double x, double z) const { return planet_->height_at(x, z); }

Vector2 PlanetWorld::drawn_ground(double x, double z, int level) {
    ERR_FAIL_COND_V(!planet_->loaded(), Vector2());
    const auto [h, wl] = planet_->drawn_ground(x, z, level);
    return Vector2(h, wl);
}

PackedFloat64Array PlanetWorld::ray_ground(double ox, double oy, double oz, const Vector3& dir, float exag, int level, double step, float top) {
    PackedFloat64Array out;
    ERR_FAIL_COND_V(!planet_->loaded(), out);
    ERR_FAIL_COND_V(step <= 0.0, out);
    std::array<double, 3> hit{};
    if (planet_->ray_ground({ ox, oy, oz }, { dir.x, dir.y, dir.z }, exag, level, step, top, hit))
        for (const double v : hit) out.push_back(v);
    return out;
}

float PlanetWorld::height_bound(double x0, double z0, double x1, double z1) const {
    ERR_FAIL_COND_V(!planet_->loaded(), 0.f);
    return planet_->height_bound(x0, z0, x1, z1);
}

void PlanetWorld::invalidate(double x0, double z0, double x1, double z1) { planet_->invalidate({ { x0, z0, x1, z1 } }, true); }
double PlanetWorld::page_reach(int level) const { return planet_->page_reach(std::clamp(level, 0, pl::PAGE_LEVELS - 1)); }
double PlanetWorld::chunk_reach(int level) const { return planet_->chunk_reach(std::clamp(level, 0, pl::MAX_SYMBOL_LEVEL)); }
double PlanetWorld::ribbon_reach() const { return planet_->ribbon_reach(); }

Array PlanetWorld::page_images(int level, int px, int pz) {
    ERR_FAIL_COND_V(!planet_->loaded(), Array());
    ERR_FAIL_INDEX_V(level, pl::PAGE_LEVELS, Array());
    ERR_FAIL_INDEX_V(pz, planet_->pages_z(level), Array());
    const auto page = planet_->page(level, px, pz);
    Array out;
    out.push_back(Image::create_from_data(pl::PAGE_SIDE, pl::PAGE_SIDE, false, Image::FORMAT_RGBAH,
        pack_hw_half(page->hw, static_cast<float>(pl::texel_size(level)))));
    for (const auto* v : { &page->a, &page->b, &page->c }) out.push_back(Image::create_from_data(pl::PAGE_SIDE, pl::PAGE_SIDE, false, Image::FORMAT_RGBA8, bytes_of(v->data(), v->size())));
    return out;
}

int PlanetWorld::max_level() const { return pl::MAX_SYMBOL_LEVEL; }
double PlanetWorld::chunk_size(int level) const { return pl::chunk_size(level); }

Dictionary PlanetWorld::build_chunk(int level, int cx, int cz) {
    ERR_FAIL_COND_V(!planet_->loaded(), Dictionary());
    int count = 0;
    const auto buffers = planet_->build_chunk(level, cx, cz, &count);
    return buffers_to_dict(buffers, count);
}

int PlanetWorld::ribbon_bands() const { return pl::RIBBON_BANDS; }
double PlanetWorld::ribbon_tile_size(int band) const { return pl::ribbon_tile_size(band); }

Array PlanetWorld::ribbon_tile(int what, int band, int tx, int tz) {
    ERR_FAIL_COND_V(!planet_->loaded(), Array());
    ERR_FAIL_INDEX_V(what, 3, Array());
    ERR_FAIL_INDEX_V(band, pl::RIBBON_BANDS, Array());
    return ribbon_to_arrays(planet_->ribbon_tile(what, band, tx, tz));
}

Array PlanetWorld::labels(double x0, double z0, double x1, double z1, int level, int page_level, double mpp, int max_count) {
    Array out;
    ERR_FAIL_COND_V(!planet_->loaded(), out);
    ERR_FAIL_INDEX_V(level, pl::MAX_SYMBOL_LEVEL + 1, out);
    ERR_FAIL_INDEX_V(page_level, pl::PAGE_LEVELS, out);
    for (const pl::Label& l : planet_->labels(x0, z0, x1, z1, level, page_level, mpp, max_count)) {
        Dictionary d;
        d["name"] = to_godot(l.name);
        d["x"] = l.x;
        d["y"] = l.y;
        d["z"] = l.z;
        d["population"] = l.population;
        d["location"] = static_cast<int>(l.location);
        d["rank"] = l.rank;
        d["lift_px"] = l.lift_px;
        out.push_back(d);
    }
    return out;
}

int PlanetWorld::archetype_count() const { return rota::physical::A_COUNT; }
Dictionary PlanetWorld::archetype_info(int archetype) const { return archetype_info_dict(archetype); }
Array PlanetWorld::archetype_arrays(int archetype, int seed) const { return archetype_mesh_arrays(archetype, seed); }

int PlanetWorld::location_count() const { return static_cast<int>(planet_->location_count()); }
int PlanetWorld::location_at(double x, double z) const { return planet_->loaded() ? static_cast<int>(planet_->location_at(x, z)) : -1; }

int PlanetWorld::find_location(const String& name) const {
    const std::uint32_t l = planet_->find_location(name.utf8().get_data());
    return l < planet_->location_count() ? static_cast<int>(l) : -1;
}

Dictionary PlanetWorld::location_info(int location) const {
    ERR_FAIL_INDEX_V(location, location_count(), Dictionary());
    static const char* KOPPEN[pl::K_COUNT] = { "ocean", "tropical wet", "savanna", "desert", "steppe", "mediterranean", "humid subtropical", "oceanic", "continental",
        "subarctic", "polar" };
    static const char* CLIMATE[6] = { "", "tropical", "arid", "temperate", "continental", "polar" };
    static const char* VEG[pl::VEG_COUNT] = { "", "barren", "sparse", "grassland", "lush", "woods", "forested", "jungle" };
    static const char* TOPO[6] = { "", "dunes", "flatland", "hills", "mountains", "wetlands" };
    const pl::LocationGeo& g = planet_->location(static_cast<std::uint32_t>(location));
    Dictionary d;
    d["name"] = to_godot(g.name);
    d["land"] = planet_->geography().is_land(static_cast<std::uint32_t>(location));
    d["lat"] = g.lat;
    d["lon"] = g.lon;
    d["koppen"] = KOPPEN[g.koppen];
    d["climate"] = CLIMATE[g.climate];
    d["vegetation"] = VEG[g.vegetation];
    d["topography"] = TOPO[g.topography];
    d["coastal"] = g.coastal;
    d["land_km2"] = g.land_km2;
    d["has_seat"] = g.has_seat;
    d["seat_x"] = g.seat_x;
    d["seat_z"] = g.seat_z;
    d["port"] = g.port;
    PackedFloat64Array b;
    for (const double v : g.bounds) b.push_back(v);
    d["bounds"] = b;
    return d;
}

Dictionary PlanetWorld::location_state(int location) const {
    ERR_FAIL_INDEX_V(location, location_count(), Dictionary());
    const auto s = planet_->state(static_cast<std::uint32_t>(location));
    Dictionary d;
    d["population"] = s.population;
    d["agriculture"] = s.agriculture;
    d["forestry"] = s.forestry;
    d["infrastructure"] = s.infrastructure;
    d["industry"] = s.industry;
    d["wealth"] = s.wealth;
    return d;
}

Dictionary PlanetWorld::set_location_state(int location, const Dictionary& values) {
    ERR_FAIL_INDEX_V(location, location_count(), Dictionary());
    auto s = planet_->state(static_cast<std::uint32_t>(location));
    s.population = values.get("population", s.population);
    s.agriculture = values.get("agriculture", s.agriculture);
    s.forestry = values.get("forestry", s.forestry);
    s.infrastructure = values.get("infrastructure", s.infrastructure);
    s.industry = values.get("industry", s.industry);
    s.wealth = values.get("wealth", s.wealth);
    const pl::Planet::StateReach reach = planet_->set_state(static_cast<std::uint32_t>(location), s);
    auto flat = [](const std::vector<std::array<double, 4>>& rects) {
        PackedFloat64Array out;
        for (const auto& r : rects)
            for (const double v : r) out.push_back(v);
        return out;
    };
    Dictionary d;
    d["land"] = flat(reach.land);
    d["roads"] = flat(reach.roads);
    return d;
}

float PlanetWorld::get_era() const { return planet_->era(); }
void PlanetWorld::set_era(float era) { planet_->set_era(era); }

Array PlanetWorld::get_params() const {
    pl::Params p = planet_->params();
    const pl::Params defaults;
    Array out;
    for (const ParamDef& d : PARAMS) {
        Dictionary e;
        e["key"] = d.key;
        e["studio"] = d.studio;
        e["label"] = d.label;
        e["min"] = d.min;
        e["max"] = d.max;
        e["step"] = d.step;
        e["value"] = d.ref(p);
        pl::Params dc = defaults;
        e["default"] = d.ref(dc);
        out.push_back(e);
    }
    return out;
}

bool PlanetWorld::set_param(const String& key, float value) {
    const ParamDef* d = find_param(key);
    if (!d) return false;
    pl::Params p = planet_->params();
    d->ref(p) = std::clamp(value, d->min, d->max);
    planet_->set_params(p);
    return true;
}

float PlanetWorld::get_param(const String& key) const {
    const ParamDef* d = find_param(key);
    ERR_FAIL_NULL_V(d, 0.f);
    pl::Params p = planet_->params();
    return d->ref(p);
}

int64_t PlanetWorld::params_version() const { return static_cast<int64_t>(planet_->params_version()); }

Array PlanetWorld::inspect(double x, double z) {
    Array out;
    if (!planet_->loaded()) return out;
    for (const auto& [k, v] : planet_->inspect(x, z)) {
        Array row;
        row.push_back(to_godot(k));
        row.push_back(to_godot(v));
        out.push_back(row);
    }
    return out;
}

Dictionary PlanetWorld::stats() {
    auto& s = planet_->stats();
    Dictionary d;
    d["pages_generated"] = static_cast<int64_t>(s.pages_generated.load());
    d["page_hits"] = static_cast<int64_t>(s.page_hits.load());
    d["page_waits"] = static_cast<int64_t>(s.page_waits.load());
    d["page_ms"] = s.page_ms_x1000.load() / 1000.0;
    d["chunks_built"] = static_cast<int64_t>(s.chunks_built.load());
    d["chunk_ms"] = s.chunk_ms_x1000.load() / 1000.0;
    d["ribbons_built"] = static_cast<int64_t>(s.ribbons_built.load());
    d["ribbon_ms"] = s.ribbon_ms_x1000.load() / 1000.0;
    d["routes_refined"] = static_cast<int64_t>(s.routes_refined.load());
    d["route_hits"] = static_cast<int64_t>(s.route_hits.load());
    d["route_ms"] = s.route_ms_x1000.load() / 1000.0;
    d["river_curves"] = static_cast<int64_t>(s.river_polylines.load());
    d["page_cache"] = static_cast<int64_t>(planet_->page_cache_count());
    d["page_cache_capacity"] = static_cast<int64_t>(planet_->page_cache_capacity);
    d["page_cache_mb"] = planet_->page_cache_bytes() / 1048576.0;
    d["ground_cache"] = static_cast<int64_t>(planet_->ground_cache_count());
    d["ground_hits"] = static_cast<int64_t>(s.ground_hits.load());
    d["ground_cache_mb"] = planet_->ground_cache_bytes() / 1048576.0;
    d["route_cache"] = static_cast<int64_t>(planet_->route_cache_count());
    d["river_cache"] = static_cast<int64_t>(planet_->river_cache_count());
    d["macro_mb"] = planet_->macro_bytes() / 1048576.0;
    d["river_nodes"] = static_cast<int64_t>(planet_->river_node_count());
    d["trunk_edges"] = static_cast<int64_t>(planet_->trunk_edge_count());
    return d;
}

void PlanetWorld::_bind_methods() {
    ClassDB::bind_method(D_METHOD("load", "map_rgb", "width", "height", "locations_text", "straits_text", "height_rgb", "height_offset", "height_scale", "planet_csv"),
        &PlanetWorld::load);
    ClassDB::bind_method(D_METHOD("load_timings"), &PlanetWorld::load_timings);
    ClassDB::bind_method(D_METHOD("width_m"), &PlanetWorld::width_m);
    ClassDB::bind_method(D_METHOD("depth_m"), &PlanetWorld::depth_m);
    ClassDB::bind_method(D_METHOD("equator_z"), &PlanetWorld::equator_z);
    ClassDB::bind_method(D_METHOD("map_size"), &PlanetWorld::map_size);
    ClassDB::bind_method(D_METHOD("page_levels"), &PlanetWorld::page_levels);
    ClassDB::bind_method(D_METHOD("page_side"), &PlanetWorld::page_side);
    ClassDB::bind_method(D_METHOD("page_size", "level"), &PlanetWorld::page_size);
    ClassDB::bind_method(D_METHOD("pages_x", "level"), &PlanetWorld::pages_x);
    ClassDB::bind_method(D_METHOD("pages_z", "level"), &PlanetWorld::pages_z);
    ClassDB::bind_method(D_METHOD("height_at", "x", "z"), &PlanetWorld::height_at);
    ClassDB::bind_method(D_METHOD("drawn_ground", "x", "z", "level"), &PlanetWorld::drawn_ground);
    ClassDB::bind_method(D_METHOD("ray_ground", "ox", "oy", "oz", "dir", "exag", "level", "step", "top"), &PlanetWorld::ray_ground);
    ClassDB::bind_method(D_METHOD("height_bound", "x0", "z0", "x1", "z1"), &PlanetWorld::height_bound);
    ClassDB::bind_method(D_METHOD("invalidate", "x0", "z0", "x1", "z1"), &PlanetWorld::invalidate);
    ClassDB::bind_method(D_METHOD("page_reach", "level"), &PlanetWorld::page_reach);
    ClassDB::bind_method(D_METHOD("chunk_reach", "level"), &PlanetWorld::chunk_reach);
    ClassDB::bind_method(D_METHOD("ribbon_reach"), &PlanetWorld::ribbon_reach);
    ClassDB::bind_method(D_METHOD("page_images", "level", "px", "pz"), &PlanetWorld::page_images);
    ClassDB::bind_method(D_METHOD("max_level"), &PlanetWorld::max_level);
    ClassDB::bind_method(D_METHOD("chunk_size", "level"), &PlanetWorld::chunk_size);
    ClassDB::bind_method(D_METHOD("build_chunk", "level", "cx", "cz"), &PlanetWorld::build_chunk);
    ClassDB::bind_method(D_METHOD("ribbon_bands"), &PlanetWorld::ribbon_bands);
    ClassDB::bind_method(D_METHOD("ribbon_tile_size", "band"), &PlanetWorld::ribbon_tile_size);
    ClassDB::bind_method(D_METHOD("ribbon_tile", "what", "band", "tx", "tz"), &PlanetWorld::ribbon_tile);
    ClassDB::bind_method(D_METHOD("labels", "x0", "z0", "x1", "z1", "level", "page_level", "mpp", "max_count"), &PlanetWorld::labels);
    ClassDB::bind_method(D_METHOD("archetype_count"), &PlanetWorld::archetype_count);
    ClassDB::bind_method(D_METHOD("archetype_info", "archetype"), &PlanetWorld::archetype_info);
    ClassDB::bind_method(D_METHOD("archetype_arrays", "archetype", "seed"), &PlanetWorld::archetype_arrays);
    ClassDB::bind_method(D_METHOD("location_count"), &PlanetWorld::location_count);
    ClassDB::bind_method(D_METHOD("location_at", "x", "z"), &PlanetWorld::location_at);
    ClassDB::bind_method(D_METHOD("find_location", "name"), &PlanetWorld::find_location);
    ClassDB::bind_method(D_METHOD("location_info", "location"), &PlanetWorld::location_info);
    ClassDB::bind_method(D_METHOD("location_state", "location"), &PlanetWorld::location_state);
    ClassDB::bind_method(D_METHOD("set_location_state", "location", "values"), &PlanetWorld::set_location_state);
    ClassDB::bind_method(D_METHOD("get_era"), &PlanetWorld::get_era);
    ClassDB::bind_method(D_METHOD("set_era", "era"), &PlanetWorld::set_era);
    ClassDB::bind_method(D_METHOD("get_params"), &PlanetWorld::get_params);
    ClassDB::bind_method(D_METHOD("set_param", "key", "value"), &PlanetWorld::set_param);
    ClassDB::bind_method(D_METHOD("get_param", "key"), &PlanetWorld::get_param);
    ClassDB::bind_method(D_METHOD("params_version"), &PlanetWorld::params_version);
    ClassDB::bind_method(D_METHOD("inspect", "x", "z"), &PlanetWorld::inspect);
    ClassDB::bind_method(D_METHOD("stats"), &PlanetWorld::stats);
}

}
