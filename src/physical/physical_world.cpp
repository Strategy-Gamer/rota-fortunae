#include "physical_world.h"

#include "core/hash.h"
#include "core/noise.h"
#include "core/parallel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace rota::physical {

using noise::lerp;
using noise::saturate;
using noise::smoothstep;

namespace {

constexpr float PI = 3.14159265f;
using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr float SYMBOL_POPULATION = 25.f; // people a settlement needs per 2^level to keep a symbol
constexpr float LANE_HALF_WIDTH = 1.25f; // farm lanes between field blocks; terrain.gdshader draws them
constexpr int DIFF_TILE = 16;            // base cells per side of a change-tracking tile
constexpr int ROUTE_STREET_KIND = 5;     // ribbon kinds 5..7: town streets by level; ribbon.gdshader matches

std::int64_t bin_key(int a, int b) { return (static_cast<std::int64_t>(a) << 32) ^ static_cast<std::uint32_t>(b); }

struct Rgb {
    float r, g, b;
};
Rgb hex(int h) { return { ((h >> 16) & 255) / 255.f, ((h >> 8) & 255) / 255.f, (h & 255) / 255.f }; }
Rgb jitter(Rgb c, std::uint32_t h, float amount) {
    const float k = 1.f + amount * (unit(h) - 0.5f) * 2.f;
    const float t = amount * (unit(rehash(h, 9)) - 0.5f);
    return { saturate(c.r * k + t * 0.3f), saturate(c.g * k), saturate(c.b * k - t * 0.3f) };
}

// Annual mean temperature for the shaders' seasonal snow, -10..30 C in the 6-bit extra.
float temp_code(float t) { return saturate((t + 10.f) / 40.f); }

// Two colours travel as 6-bit channels plus a 6-bit extra in one float (exact below 2^24).
float pack(Rgb c, float extra) {
    auto q = [](float v) { return static_cast<std::uint32_t>(std::lround(saturate(v) * 63.f)); };
    return static_cast<float>((q(c.r) << 18) | (q(c.g) << 12) | (q(c.b) << 6) | q(extra));
}

// MultiMesh layout: 3x4 row-major transform, then custom (id + hash fraction, symbol scale, colour a, colour b).
void push_instance(std::vector<float>& buf, float x, float y, float z, float yaw, float sx, float sy, float sz, int id, float hash, float scale, Rgb a,
    float extra_a, Rgb b = { 0.f, 0.f, 0.f }, float extra_b = 0.f) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float v[PhysicalWorld::INSTANCE_FLOATS] = { c * sx, 0.f, -s * sz, x, 0.f, sy, 0.f, y, s * sx, 0.f, c * sz, z, static_cast<float>(id) + std::min(hash, 0.999f) * 0.999f, scale,
        pack(a, extra_a), pack(b, extra_b) };
    buf.insert(buf.end(), v, v + PhysicalWorld::INSTANCE_FLOATS);
}

const int SPECIES_COLOUR[SP_COUNT] = { 0x4d7a2c, 0x2d5236, 0x3f6634, 0x2b4a2e, 0x7c8c5a, 0x5d8a38, 0x6a7a3c, 0x5c8a38, 0x3f8c2a, 0x7a8838, 0x5a8a58 };
const int BLOOM_COLOUR[3] = { 0xd9b83a, 0xc4527a, 0xd8742e }; // flowering crowns that break up a rainforest canopy
constexpr float JUNGLE_BLOOM = 0.04f;

int building_importance(int kind) {
    switch (kind) {
    case B_CHURCH: case B_TEMPLE: case B_LIGHTHOUSE: return 10;
    case B_TOWER: return 9;
    case B_APARTMENT: return 8;
    case B_FACTORY: case B_TOWNHOUSE: return 7;
    case B_WALL: return 6;
    case B_VILLA: return 5;
    case B_HOUSE: return 4;
    case B_COTTAGE: case B_WAREHOUSE: return 3;
    default: return 2;
    }
}

} // namespace

PhysicalWorld::PhysicalWorld() { define_params(); }

void PhysicalWorld::define_params() {
    defs_.clear();
    auto add = [&](const char* key, const char* studio, const char* label, const char* lo, const char* hi, float mn, float mx, float step, int stage, float* ptr) {
        defs_.push_back({ key, studio, label, lo, hi, mn, mx, *ptr, step, stage, ptr });
    };
    upsample_ = static_cast<float>(terrain_params_.upsample);
    TerrainParams& T = terrain_params_;
    add("upsample", "Terrain", "Detail resolution", "as measured", "4x finer", 1, 4, 1, STAGE_TERRAIN, &upsample_);
    add("lowland_smoothing", "Terrain", "Smooth the plains", "raw whole-metre steps", "smooth", 0, 1, 0.05f, STAGE_TERRAIN, &T.lowland_smoothing);
    add("detail_amount", "Terrain", "Made-up relief", "as measured", "rugged", 0, 1.5f, 0.05f, STAGE_TERRAIN, &T.detail_amount);
    add("detail_wavelength", "Terrain", "Relief grain (m)", "fine", "broad", 120, 1500, 10, STAGE_TERRAIN, &T.detail_wavelength);
    add("ridge_sharpness", "Terrain", "Ridges", "rounded", "knife edges", 0, 1, 0.05f, STAGE_TERRAIN, &T.ridge_sharpness);
    add("stream_density", "Terrain", "How many streams", "only the real rivers", "a stream in every hollow", 0, 1, 0.02f, STAGE_TERRAIN, &T.stream_density);
    add("stream_wander", "Terrain", "Branching", "straight down the slope", "wandering", 0, 1, 0.05f, STAGE_TERRAIN, &T.stream_wander);
    add("river_threshold_km2", "Terrain", "Water shows from (km2 drained)", "every stream", "great rivers only", 2, 600, 1, STAGE_TERRAIN, &T.river_threshold_km2);
    add("carve_depth", "Terrain", "How deep the greatest river cuts (m)", "not at all", "a gorge", 0, 250, 1, STAGE_TERRAIN, &T.carve_depth);
    add("valley_width", "Terrain", "Valley width (m)", "a slot", "a broad vale", 100, 3000, 10, STAGE_TERRAIN, &T.valley_width);
    add("wider_downstream", "Terrain", "Wider downstream", "same everywhere", "headwaters narrow", 0, 1, 0.05f, STAGE_TERRAIN, &T.wider_downstream);
    add("divide_mass", "Terrain", "Mass added away from streams (m)", "none", "piled on the divides", 0, 300, 1, STAGE_TERRAIN, &T.divide_mass);
    add("keep_measured", "Terrain", "Keep to the measured heights", "free", "every cell's average as measured", 0, 1, 0.05f, STAGE_TERRAIN, &T.keep_measured);
    add("terrace_step", "Terrain", "Ledges every (m)", "off", "giant steps", 0, 250, 1, STAGE_TERRAIN, &T.terrace_step);
    add("terrace_sharpness", "Terrain", "Ledge sharpness", "soft", "cliffs", 0, 1, 0.05f, STAGE_TERRAIN, &T.terrace_sharpness);
    add("sea_level", "Terrain", "Sea level (m)", "drained", "flooded", -80, 80, 1, STAGE_TERRAIN, &T.sea_level);
    add("river_width_scale", "Terrain", "River width", "threads", "broad", 0.3f, 3, 0.05f, STAGE_TERRAIN, &T.river_width_scale);

    ClimateParams& C = climate_params_;
    add("sea_level_temperature", "Vegetation", "Lowland temperature (C)", "polar", "tropical", -8, 30, 0.5f, STAGE_ECOLOGY, &C.sea_level_temperature);
    add("lapse_rate", "Vegetation", "Cooling with altitude (C/km)", "gentle", "steep", 3, 9, 0.1f, STAGE_ECOLOGY, &C.lapse_rate);
    add("precipitation", "Vegetation", "Rainfall (mm/yr)", "desert", "monsoon", 50, 3000, 10, STAGE_ECOLOGY, &C.precipitation);
    add("orographic", "Vegetation", "Mountains catch rain", "no", "strongly", 0, 2, 0.05f, STAGE_ECOLOGY, &C.orographic);
    add("rain_shadow", "Vegetation", "Rain shadow", "none", "dry lee slopes", 0, 1, 0.05f, STAGE_ECOLOGY, &C.rain_shadow);
    add("wind_from", "Vegetation", "Wet wind from (deg)", "north", "north again", 0, 360, 5, STAGE_ECOLOGY, &C.wind_from);
    add("summer_drought", "Vegetation", "Summer drought", "rain all year", "Mediterranean", 0, 1, 0.05f, STAGE_ECOLOGY, &C.summer_drought);
    add("treeline", "Vegetation", "Treeline (mean C)", "trees to the summits", "low treeline", -6, 8, 0.25f, STAGE_ECOLOGY, &C.treeline);
    add("riparian", "Vegetation", "Green river banks", "dry", "lush", 0, 1.5f, 0.05f, STAGE_ECOLOGY, &C.riparian);
    add("forest_cover", "Vegetation", "Natural forest", "open country", "dense wildwood", 0, 2, 0.05f, STAGE_ECOLOGY, &C.forest_cover);
    ScatterParams& S = scatter_params_;
    add("tree_spacing", "Vegetation", "Tree spacing (m)", "packed", "sparse", 4, 20, 0.5f, STAGE_OBJECTS, &S.tree_spacing);
    add("tree_size", "Vegetation", "Tree size", "small", "huge", 0.4f, 2.5f, 0.05f, STAGE_OBJECTS, &S.tree_size);
    add("lone_trees", "Vegetation", "Lone trees in open country", "none", "parkland", 0, 0.25f, 0.005f, STAGE_OBJECTS, &S.lone_trees);
    add("shrubs", "Vegetation", "Undergrowth and scrub", "none", "thick maquis", 0, 1, 0.05f, STAGE_OBJECTS, &S.shrubs);
    add("rocks", "Terrain", "Boulders on rocky ground", "none", "scree", 0, 1, 0.05f, STAGE_OBJECTS, &S.rocks);

    HumanParams& H = human_params_;
    add("hectares_per_person", "Agriculture", "Farmland per person (ha)", "garden plots", "extensive", 0.1f, 2, 0.05f, STAGE_LAND_USE, &H.hectares_per_person);
    add("pasture_per_person", "Agriculture", "Grazing per person (ha)", "none", "herding", 0, 2, 0.05f, STAGE_LAND_USE, &H.pasture_per_person);
    add("terracing", "Agriculture", "Terracing", "flat land only", "terraced mountainsides", 0, 1, 0.05f, STAGE_LOCATIONS, &H.terracing);
    add("access_scale", "Agriculture", "Fields reach from villages (h)", "close by", "far out", 0.5f, 8, 0.1f, STAGE_LAND_USE, &H.access_scale);
    add("field_size", "Agriculture", "Field size", "strips", "estates", 0.3f, 3, 0.05f, STAGE_OBJECTS, &H.field_size);
    add("hedgerows", "Agriculture", "Trees along field edges", "open fields", "bocage", 0, 1, 0.05f, STAGE_OBJECTS, &H.hedgerows);
    add("orchard_spacing", "Agriculture", "Orchard row spacing (m)", "dense", "wide", 4, 16, 0.5f, STAGE_OBJECTS, &S.orchard_spacing);
    add("sheep", "Agriculture", "Flocks on pasture", "none", "everywhere", 0, 1, 0.05f, STAGE_OBJECTS, &S.sheep);

    add("location_km2", "Settlement", "Location size (km2)", "small", "large", 60, 2000, 10, STAGE_LOCATIONS, &H.location_km2);
    add("village_spacing", "Settlement", "Village spacing (m)", "clustered", "scattered", 800, 8000, 50, STAGE_SETTLEMENTS, &H.village_spacing);
    add("people_per_village", "Settlement", "People per village", "hamlets", "big villages", 50, 3000, 10, STAGE_SETTLEMENTS, &H.people_per_village);
    add("house_spacing", "Settlement", "House plot (m)", "tight", "roomy", 8, 30, 0.5f, STAGE_LAYOUTS, &H.house_spacing);
    add("people_per_house", "Settlement", "People per house", "few", "crowded", 2, 16, 0.5f, STAGE_LAYOUTS, &H.people_per_house);
    add("street_wander", "Settlement", "Street layout", "straight", "winding lanes", 0, 1, 0.05f, STAGE_LAYOUTS, &H.street_wander);
    add("garden_trees", "Settlement", "Trees among houses", "none", "leafy", 0, 1, 0.05f, STAGE_OBJECTS, &H.garden_trees);
    add("building_scale", "Settlement", "Building size", "small", "large", 0.5f, 2.5f, 0.05f, STAGE_OBJECTS, &S.building_scale);
    add("smoke", "Settlement", "Chimney smoke", "none", "smoggy", 0, 2, 0.05f, STAGE_OBJECTS, &S.smoke);

    NetworkParams& N = network_params_;
    add("link_reach", "Infrastructure", "Links reach", "near neighbours", "far", 0.3f, 2, 0.05f, STAGE_NETWORK, &N.link_reach);
    add("road_reuse", "Infrastructure", "Roads merge", "trunks", "every road its own way", 0.1f, 1, 0.05f, STAGE_NETWORK, &N.road_reuse);
    add("rail_min_population", "Infrastructure", "Railway towns from (people)", "every village", "cities only", 500, 50000, 100, STAGE_NETWORK, &N.rail_min_population);
    add("rail_era", "Infrastructure", "Railways from era", "always", "never", 0, 5, 0.1f, STAGE_NETWORK, &N.rail_era);
    add("mines", "Infrastructure", "Mines worked", "none", "every lode", 0, 1, 0.05f, STAGE_NETWORK, &N.mines);

    add("density", "Simulation", "Rural density (people/km2 farmland)", "empty", "crowded", 2, 150, 1, STAGE_SETTLEMENTS, &sim_.density);
    add("population", "Simulation", "Population", "a tenth", "twenty times", 0.1f, 20, 0.05f, STAGE_SETTLEMENTS, &sim_.population);
    add("agriculture", "Simulation", "Agricultural development", "subsistence", "intensive", 0, 2, 0.05f, STAGE_LAND_USE, &sim_.agriculture);
    add("forestry", "Simulation", "Forest standing", "cleared", "untouched", 0, 2, 0.05f, STAGE_LAND_USE, &sim_.forestry);
    add("infrastructure", "Simulation", "Infrastructure", "tracks", "built up", 0, 2.5f, 0.05f, STAGE_NETWORK, &sim_.infrastructure);
    add("industry", "Simulation", "Industry", "none", "heavy", 0, 1, 0.05f, STAGE_NETWORK, &sim_.industry);
    add("wealth", "Simulation", "Wealth", "poor", "rich", 0, 2.5f, 0.05f, STAGE_LAYOUTS, &sim_.wealth);
    add("era", "Simulation", "Era", "ancient", "modern", 0, 4, 0.05f, STAGE_NETWORK, &sim_.era);
    add("season", "Simulation", "Season", "January", "December", 0, 1, 0.01f, STAGE_NONE, &sim_.season);
    add("traffic", "Simulation", "Traffic", "still", "busy", 0, 1, 0.05f, STAGE_NONE, &sim_.traffic);
    for (auto& d : defs_) d.def = *d.ptr;
}

bool PhysicalWorld::set_param(const std::string& key, float value) {
    for (auto& d : defs_) {
        if (d.key != key) continue;
        value = std::clamp(value, d.min, d.max);
        if (*d.ptr == value) return true;
        *d.ptr = value;
        if (key == "upsample") terrain_params_.upsample = static_cast<int>(value + 0.5f);
        mark_dirty(d.stage);
        return true;
    }
    return false;
}

float PhysicalWorld::get_param(const std::string& key) const {
    for (const auto& d : defs_)
        if (d.key == key) return *d.ptr;
    return 0.f;
}

void PhysicalWorld::reset_params() {
    for (auto& d : defs_) set_param(d.key, d.def);
}

void PhysicalWorld::set_seed(std::uint32_t s) {
    if (s == seed_) return;
    seed_ = s;
    terrain_params_.seed = s;
    mark_dirty(STAGE_TERRAIN);
}

void PhysicalWorld::load_heights(int w, int h, float spacing, std::vector<float> heights) {
    terrain_.source.w = w;
    terrain_.source.h = h;
    terrain_.source.v = std::move(heights);
    terrain_.spacing = spacing;
    terrain_.inflows.clear();
    places_.clear();
    mark_dirty(STAGE_TERRAIN);
}

void PhysicalWorld::generate_procedural(const ProceduralParams& p) {
    terrain_.source = generate_continent(p);
    terrain_.spacing = p.spacing;
    terrain_.inflows.clear();
    places_.clear();
    seed_ = p.seed;
    terrain_params_.seed = p.seed;
    mark_dirty(STAGE_TERRAIN);
}

void PhysicalWorld::add_inflow(float x, float z, float area_km2, const std::string& name) {
    terrain_.inflows.push_back({ x, z, area_km2, name });
    mark_dirty(STAGE_TERRAIN);
}

void PhysicalWorld::set_places(std::vector<WorldState::Settlement> places) {
    places_ = std::move(places);
    mark_dirty(STAGE_LOCATIONS);
}

void PhysicalWorld::set_location_override(int location, const WorldState::Location& values) {
    overrides_[location] = values;
    mark_dirty(STAGE_SETTLEMENTS);
}

void PhysicalWorld::clear_location_overrides() {
    overrides_.clear();
    mark_dirty(STAGE_SETTLEMENTS);
}

void PhysicalWorld::compose_state() {
    state_.locations.resize(mock_base_.size());
    for (std::size_t l = 0; l < mock_base_.size(); ++l) {
        WorldState::Location L = mock_base_[l];
        L.population *= sim_.population;
        L.agriculture = saturate(L.agriculture * sim_.agriculture);
        L.forestry = saturate(L.forestry * sim_.forestry);
        L.infrastructure = saturate(L.infrastructure * sim_.infrastructure);
        L.industry = saturate(L.industry + sim_.industry);
        L.wealth = saturate(L.wealth * sim_.wealth);
        auto it = overrides_.find(static_cast<int>(l));
        if (it != overrides_.end()) L = it->second;
        state_.locations[l] = L;
    }
    state_.settlements = places_;
    for (auto& s : state_.settlements) s.population *= sim_.population;
    state_.era = sim_.era;
    state_.season = sim_.season;
    state_.traffic = sim_.traffic;
}

void PhysicalWorld::generate() {
    timings_.clear();
    dirty_rects_.clear();
    if (dirty_ >= STAGE_NONE || terrain_.source.empty()) {
        compose_state();
        dirty_ = STAGE_NONE;
        return;
    }
    const int from = dirty_;
    auto timed = [&](const char* name, auto&& fn) {
        const auto t = Clock::now();
        fn();
        timings_.emplace_back(name, ms_since(t));
    };
    if (from <= STAGE_TERRAIN) {
        human_.layout_cache.clear();
        timed("terrain", [&] { terrain_.build(terrain_params_); });
        timings_.emplace_back("  smooth", terrain_.timings.smooth_ms);
        timings_.emplace_back("  water", terrain_.timings.water_ms);
        timings_.emplace_back("  drainage", terrain_.timings.routing_ms);
        timings_.emplace_back("  rivers", terrain_.timings.rivers_ms);
        timings_.emplace_back("  fine+carve", terrain_.timings.fine_ms);
    }
    if (from <= STAGE_ECOLOGY) timed("ecology", [&] { ecology_.build(terrain_, climate_params_, seed_); });
    if (from <= STAGE_LOCATIONS) {
        timed("locations", [&] {
            human_.build_locations(terrain_, ecology_, human_params_, seed_);
            WorldState base;
            human_.mock_state(terrain_, base, {}, 1.f);
            mock_base_ = base.locations;
        });
    }
    if (from <= STAGE_SETTLEMENTS) {
        // the rural density is part of the mock's base; named places add their own people
        for (std::size_t l = 0; l < mock_base_.size(); ++l) mock_base_[l].population = sim_.density * human_.locations.farm_potential[l];
        for (const auto& p : places_) {
            const int l = human_.locations.at(p.x, p.z, terrain_.spacing);
            if (l >= 0) mock_base_[static_cast<std::size_t>(l)].population += p.population;
        }
    }
    compose_state();
    if (from <= STAGE_SETTLEMENTS) timed("settlements", [&] { human_.build_settlements(terrain_, ecology_, state_, human_params_, seed_); });
    if (from <= STAGE_NETWORK) timed("network", [&] { network_.build(terrain_, ecology_, human_, state_, network_params_, seed_); });
    if (from <= STAGE_LAYOUTS) {
        timed("layouts", [&] {
            std::vector<std::vector<float>> roads;
            for (const Route& r : network_.routes) {
                if (r.kind == ROUTE_RAIL || r.kind == ROUTE_SEA) continue;
                std::vector<float> pts;
                pts.reserve(r.x.size() * 2);
                for (std::size_t i = 0; i < r.x.size(); ++i) {
                    pts.push_back(r.x[i]);
                    pts.push_back(r.z[i]);
                }
                roads.push_back(std::move(pts));
            }
            human_.build_layouts(terrain_, state_, human_params_, roads);
        });
    }
    if (from <= STAGE_LAND_USE) timed("land use", [&] { human_.build_land_use(terrain_, ecology_, state_, human_params_, seed_); });
    if (from <= STAGE_OBJECTS) timed("objects", [&] { prepare_objects(); });

    for (int s = from; s < STAGE_NONE; ++s) ++versions_[s];
    // what changed, for selective re-rendering
    auto settlements = settlement_marks();
    auto routes = route_marks();
    if (from <= STAGE_LOCATIONS || from == STAGE_OBJECTS) {
        dirty_rects_.push_back({ 0.f, 0.f, terrain_.width_m(), terrain_.depth_m() });
    } else {
        diff_objects(settlements, routes);
    }
    prev_cultivated_ = human_.cultivated;
    prev_forest_ = human_.forest;
    prev_urban_ = human_.urban;
    prev_settlements_ = std::move(settlements);
    prev_routes_ = std::move(routes);
    dirty_ = STAGE_NONE;
}

std::vector<PhysicalWorld::SettlementMark> PhysicalWorld::settlement_marks() const {
    std::vector<std::uint64_t> content(human_.settlements.size(), FNV_BASIS);
    for (const Building& b : human_.buildings) {
        std::uint64_t& h = content[static_cast<std::size_t>(b.settlement)];
        h = fnv1a(h, &b.x, sizeof(float) * 5);
        h = fnv1a(h, &b.kind, sizeof b.kind);
        h = fnv1a(h, &b.lit, sizeof b.lit);
    }
    std::vector<SettlementMark> out;
    out.reserve(human_.settlements.size());
    for (std::size_t i = 0; i < human_.settlements.size(); ++i) {
        const Settlement& S = human_.settlements[i];
        out.push_back({ S.seed, content[i], S.x, S.z, std::max(S.layout_radius, S.radius) + 60.f });
    }
    std::sort(out.begin(), out.end(), [](const SettlementMark& a, const SettlementMark& b) { return a.id < b.id || (a.id == b.id && a.x < b.x); });
    return out;
}

std::vector<PhysicalWorld::RouteMark> PhysicalWorld::route_marks() const {
    constexpr int T = DIFF_TILE;
    const int tw = (terrain_.source.w + T - 1) / T, th = (terrain_.source.h + T - 1) / T;
    const float ts = T * terrain_.spacing;
    std::vector<RouteMark> out;
    for (const Route& r : network_.routes) {
        if (r.kind == ROUTE_SEA || r.x.empty()) continue;
        RouteMark m;
        m.id = fnv1a(fnv1a(fnv1a(FNV_BASIS, &r.kind, sizeof r.kind), r.x.data(), r.x.size() * sizeof(float)), r.z.data(), r.z.size() * sizeof(float));
        for (std::size_t i = 0; i < r.x.size(); ++i) {
            const int tx = std::clamp(static_cast<int>(r.x[i] / ts), 0, tw - 1);
            const int ty = std::clamp(static_cast<int>(r.z[i] / ts), 0, th - 1);
            m.tiles.push_back(ty * tw + tx);
        }
        std::sort(m.tiles.begin(), m.tiles.end());
        m.tiles.erase(std::unique(m.tiles.begin(), m.tiles.end()), m.tiles.end());
        out.push_back(std::move(m));
    }
    std::sort(out.begin(), out.end(), [](const RouteMark& a, const RouteMark& b) { return a.id < b.id; });
    return out;
}

void PhysicalWorld::diff_objects(const std::vector<SettlementMark>& settlements, const std::vector<RouteMark>& routes) {
    // tiles of base cells whose land use, buildings or roads changed, merged into rows of runs
    const int w = terrain_.source.w, h = terrain_.source.h;
    if (prev_cultivated_.w != w || prev_cultivated_.h != h) {
        dirty_rects_.push_back({ 0.f, 0.f, terrain_.width_m(), terrain_.depth_m() });
        return;
    }
    constexpr int T = DIFF_TILE;
    const int tw = (w + T - 1) / T, th = (h + T - 1) / T;
    std::vector<char> tile(static_cast<std::size_t>(tw) * th, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            if (std::fabs(prev_cultivated_[i] - human_.cultivated[i]) > 0.02f || std::fabs(prev_forest_[i] - human_.forest[i]) > 0.02f ||
                std::fabs(prev_urban_[i] - human_.urban[i]) > 0.02f) {
                tile[static_cast<std::size_t>(y / T) * tw + x / T] = 1;
            }
        }
    }
    const float ts = T * terrain_.spacing;
    auto mark_disc = [&](float x, float z, float r) {
        for (int ty = std::max(0, static_cast<int>((z - r) / ts)); ty <= std::min(th - 1, static_cast<int>((z + r) / ts)); ++ty)
            for (int tx = std::max(0, static_cast<int>((x - r) / ts)); tx <= std::min(tw - 1, static_cast<int>((x + r) / ts)); ++tx)
                tile[static_cast<std::size_t>(ty) * tw + tx] = 1;
    };
    // settlements that appeared, vanished, or whose buildings changed (both lists sorted by id)
    for (std::size_t i = 0, j = 0; i < settlements.size() || j < prev_settlements_.size();) {
        const SettlementMark* a = i < settlements.size() ? &settlements[i] : nullptr;
        const SettlementMark* b = j < prev_settlements_.size() ? &prev_settlements_[j] : nullptr;
        if (a && (!b || a->id < b->id)) {
            mark_disc(a->x, a->z, a->r);
            ++i;
        } else if (b && (!a || b->id < a->id)) {
            mark_disc(b->x, b->z, b->r);
            ++j;
        } else {
            if (a->content != b->content) {
                mark_disc(a->x, a->z, a->r);
                mark_disc(b->x, b->z, b->r);
            }
            ++i;
            ++j;
        }
    }
    // routes that appeared or vanished (a rerouted road is both)
    for (std::size_t i = 0, j = 0; i < routes.size() || j < prev_routes_.size();) {
        const RouteMark* a = i < routes.size() ? &routes[i] : nullptr;
        const RouteMark* b = j < prev_routes_.size() ? &prev_routes_[j] : nullptr;
        const RouteMark* changed = nullptr;
        if (a && (!b || a->id < b->id)) {
            changed = a;
            ++i;
        } else if (b && (!a || b->id < a->id)) {
            changed = b;
            ++j;
        } else {
            ++i;
            ++j;
        }
        if (changed)
            for (const int t : changed->tiles) tile[static_cast<std::size_t>(t)] = 1;
    }
    for (int ty = 0; ty < th; ++ty) {
        int run = -1;
        for (int tx = 0; tx <= tw; ++tx) {
            const bool on = tx < tw && tile[static_cast<std::size_t>(ty) * tw + tx];
            if (on && run < 0) run = tx;
            if (!on && run >= 0) {
                dirty_rects_.push_back({ static_cast<float>(run) * ts, static_cast<float>(ty) * ts, static_cast<float>(tx) * ts, static_cast<float>(ty + 1) * ts });
                run = -1;
            }
        }
    }
}

void PhysicalWorld::prepare_objects() {
    route_cum_.assign(network_.routes.size(), {});
    route_box_.assign(network_.routes.size(), { 1e30f, 1e30f, -1e30f, -1e30f });
    for (std::size_t ri = 0; ri < network_.routes.size(); ++ri) {
        const Route& r = network_.routes[ri];
        auto& cum = route_cum_[ri];
        auto& box = route_box_[ri];
        cum.assign(r.x.size(), 0.f);
        for (std::size_t i = 0; i < r.x.size(); ++i) {
            if (i > 0) cum[i] = cum[i - 1] + std::hypot(r.x[i] - r.x[i - 1], r.z[i] - r.z[i - 1]);
            box = { std::min(box[0], r.x[i]), std::min(box[1], r.z[i]), std::max(box[2], r.x[i]), std::max(box[3], r.z[i]) };
        }
    }
    // building symbols per level: one representative per cell, the cell doubling each level
    building_levels_.assign(MAX_LEVEL + 1, {});
    const auto& B = human_.buildings;
    for (const Building& b : B) building_levels_[0].push_back({ b.x, b.z, b.angle, b.width, b.depth, b.kind, b.hash, b.settlement, b.lit });
    for (int k = 1; k <= MAX_LEVEL; ++k) {
        const float cell = human_params_.house_spacing * 1.1f * static_cast<float>(1 << k);
        // smaller places drop out as the view pulls back, as on a map
        const float min_population = SYMBOL_POPULATION * static_cast<float>(1 << k);
        std::map<std::int64_t, int> best;
        for (std::size_t i = 0; i < B.size(); ++i) {
            const Building& b = B[i];
            if (b.kind == B_WALL || b.kind == B_PIER || b.kind == B_CRANE) continue;
            if (b.settlement >= 0 && human_.settlements[static_cast<std::size_t>(b.settlement)].population < min_population) continue;
            const std::int64_t key = bin_key(static_cast<int>(std::floor(b.x / cell)), static_cast<int>(std::floor(b.z / cell)));
            auto it = best.find(key);
            const float score = static_cast<float>(building_importance(b.kind)) + unit(b.hash) * 2.5f;
            if (it == best.end()) {
                best[key] = static_cast<int>(i);
            } else {
                const Building& o = B[static_cast<std::size_t>(it->second)];
                if (score > static_cast<float>(building_importance(o.kind)) + unit(o.hash) * 2.5f) it->second = static_cast<int>(i);
            }
        }
        for (const auto& [key, i] : best) {
            const Building& b = B[static_cast<std::size_t>(i)];
            building_levels_[static_cast<std::size_t>(k)].push_back({ b.x, b.z, b.angle, b.width, b.depth, b.kind, b.hash, b.settlement, b.lit });
        }
    }
    building_bins_.clear();
    for (std::size_t i = 0; i < B.size(); ++i) building_bins_[bin_key(static_cast<int>(std::floor(B[i].x / 64.f)), static_cast<int>(std::floor(B[i].z / 64.f)))].push_back(static_cast<int>(i));
    road_bins_.clear();
    for (const Route& r : network_.routes) {
        if (r.kind == ROUTE_SEA) continue;
        const float half = r.kind == ROUTE_HIGHWAY ? 7.f : (r.kind == ROUTE_RAIL ? 4.f : (r.kind == ROUTE_ROAD ? 4.f : 2.5f));
        for (std::size_t i = 0; i < r.x.size(); ++i) road_bins_[bin_key(static_cast<int>(std::floor(r.x[i] / 64.f)), static_cast<int>(std::floor(r.z[i] / 64.f)))].push_back({ r.x[i], r.z[i], half });
    }
    for (const River& rv : terrain_.rivers) {
        if (!rv.visible) continue;
        for (std::size_t i = 0; i < rv.x.size(); ++i) road_bins_[bin_key(static_cast<int>(std::floor(rv.x[i] / 64.f)), static_cast<int>(std::floor(rv.z[i] / 64.f)))].push_back({ rv.x[i], rv.z[i], rv.width[i] * 0.5f + 1.f });
    }
}

std::vector<std::vector<float>> PhysicalWorld::build_chunk(int level, int cx, int cz, int* instance_count) const {
    std::vector<std::vector<float>> out(A_COUNT);
    int count = 0;
    if (terrain_.height.empty()) {
        if (instance_count) *instance_count = 0;
        return out;
    }
    level = std::clamp(level, 0, MAX_LEVEL);
    const float scale = static_cast<float>(1 << level);
    const float C = chunk_size(level);
    const float x0 = static_cast<float>(cx) * C, z0 = static_cast<float>(cz) * C;
    const float x1 = x0 + C, z1 = z0 + C;
    const float s = terrain_.spacing;
    const Ecology& E = ecology_;
    const Human& H = human_;
    auto base = [&](const Grid<float>& g, float x, float z) { return g.bilinear(x / s - 0.5f, z / s - 0.5f); };
    auto water_at = [&](float x, float z) {
        const int ix = std::clamp(static_cast<int>(x / s), 0, terrain_.source.w - 1);
        const int iz = std::clamp(static_cast<int>(z / s), 0, terrain_.source.h - 1);
        return terrain_.height_at(x, z) < terrain_.water_level.at(ix, iz) + 0.3f;
    };
    auto occupied = [&](float x, float z, float r) {
        const int bx = static_cast<int>(std::floor(x / 64.f)), bz = static_cast<int>(std::floor(z / 64.f));
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                const std::int64_t k = bin_key(bx + dx, bz + dz);
                auto it = building_bins_.find(k);
                if (it != building_bins_.end()) {
                    for (int i : it->second) {
                        const Building& b = H.buildings[static_cast<std::size_t>(i)];
                        const float rr = 0.55f * std::max(b.width, b.depth) * scatter_params_.building_scale + r;
                        if ((b.x - x) * (b.x - x) + (b.z - z) * (b.z - z) < rr * rr) return true;
                    }
                }
                auto rt = road_bins_.find(k);
                if (rt != road_bins_.end()) {
                    for (const auto& q : rt->second) {
                        const float rr = q[2] + r;
                        if ((q[0] - x) * (q[0] - x) + (q[1] - z) * (q[1] - z) < rr * rr) return true;
                    }
                }
            }
        }
        return false;
    };

    const std::uint32_t lsalt = static_cast<std::uint32_t>(level) * 0x9e3779b9U;
    const bool mediterranean = climate_params_.summer_drought > 0.45f;

    // --- trees and scrub ---
    {
        const float sp = scatter_params_.tree_spacing * scale;
        const int gx0 = static_cast<int>(std::floor(x0 / sp)) - 1, gx1 = static_cast<int>(std::floor(x1 / sp)) + 1;
        const int gz0 = static_cast<int>(std::floor(z0 / sp)) - 1, gz1 = static_cast<int>(std::floor(z1 / sp)) + 1;
        for (int gj = gz0; gj <= gz1; ++gj) {
            for (int gi = gx0; gi <= gx1; ++gi) {
                const std::uint32_t h = hash2(gi, gj, SALT_TREE ^ lsalt);
                const float px = (static_cast<float>(gi) + 0.1f + 0.8f * unit(h)) * sp;
                const float pz = (static_cast<float>(gj) + 0.1f + 0.8f * unit(rehash(h, 1))) * sp;
                if (px < x0 || px >= x1 || pz < z0 || pz >= z1) continue;
                if (px < 0 || pz < 0 || px >= terrain_.width_m() || pz >= terrain_.depth_m()) continue;
                const float F = base(H.forest, px, pz);
                const float U = base(H.urban, px, pz);
                const float Cu = base(H.cultivated, px, pz);
                const float r = unit(rehash(h, 2));
                const float T = base(E.temperature, px, pz);
                const float AI = base(E.aridity, px, pz);
                const float wet = base(E.wetness, px, pz);
                const float rock = base(E.rock, px, pz);
                float p_tree = F + scatter_params_.lone_trees * (1.f - F) * (1.f - 0.8f * Cu) * (1.f - U);
                const float garden = level <= 1 ? human_params_.garden_trees * U * 0.3f : 0.f;
                p_tree += garden;
                int species = -1;
                if (r < p_tree) {
                    auto w = species_weights(T, AI, wet, rock);
                    if (U > 0.15f && mediterranean) {
                        w[SP_CYPRESS] += 1.2f * U;
                        w[SP_OLIVE] += 0.6f * U;
                    }
                    if (r >= F) w[SP_SHRUB] *= 0.3f; // lone trees are trees
                    float total = 0.f;
                    for (float v : w) total += v;
                    if (total > 1e-4f) {
                        float pick = unit(rehash(h, 3)) * total;
                        for (int k = 0; k < SP_COUNT; ++k) {
                            pick -= w[static_cast<std::size_t>(k)];
                            if (pick <= 0.f) {
                                species = k;
                                break;
                            }
                        }
                        if (species < 0) species = SP_COUNT - 1;
                    }
                } else if (level <= 2 && scatter_params_.shrubs > 0.f) {
                    const float shrub = scatter_params_.shrubs * 0.35f * smoothstep(0.15f, 0.5f, AI) * smoothstep(4.f, 12.f, T) * (1.f - Cu) * (1.f - U) * (1.f - 0.5f * F);
                    if (r < p_tree + shrub) species = SP_SHRUB;
                }
                if (species < 0) continue;
                if (water_at(px, pz)) continue;
                const float size = archetype_info(species).footprint * scatter_params_.tree_size * (0.7f + 0.6f * unit(rehash(h, 4))) * scale;
                if (level == 0 && occupied(px, pz, size * 0.3f)) continue;
                const float py = terrain_.height_at(px, pz);
                const float sy = size * (0.85f + 0.35f * unit(rehash(h, 5)));
                Rgb col = jitter(hex(SPECIES_COLOUR[species]), rehash(h, 6), species == SP_JUNGLE ? 0.3f : 0.16f);
                if (species == SP_JUNGLE && unit(rehash(h, 10)) < JUNGLE_BLOOM) col = hex(BLOOM_COLOUR[rehash(h, 11) % 3U]);
                // drier and higher ground greys the foliage a little
                const float dry = 1.f - smoothstep(0.3f, 1.f, AI);
                col = { lerp(col.r, col.r * 1.08f + 0.04f, dry), lerp(col.g, col.g * 1.02f, dry), lerp(col.b, col.b * 0.9f, dry) };
                push_instance(out[static_cast<std::size_t>(A_TREE_FIRST + species)], px, py, pz, unit(rehash(h, 7)) * 2.f * PI, size, sy, size, species,
                    unit(rehash(h, 9)), scale, col, temp_code(T));
                ++count;
            }
        }
    }

    // --- orchards, olive groves and hedgerows, aligned with the parcels the terrain shader draws ---
    if (level <= 2) {
        const float fscale = static_cast<float>(1 << std::max(0, level - 1));
        const float block = 380.f * human_params_.field_size * fscale;
        const float strip = 34.f * human_params_.field_size * fscale;
        const float sp = scatter_params_.orchard_spacing * scale;
        const int bx0 = static_cast<int>(std::floor(x0 / block)) - 1, bx1 = static_cast<int>(std::floor(x1 / block)) + 1;
        const int bz0 = static_cast<int>(std::floor(z0 / block)) - 1, bz1 = static_cast<int>(std::floor(z1 / block)) + 1;
        for (int bj = bz0; bj <= bz1; ++bj) {
            for (int bi = bx0; bi <= bx1; ++bi) {
                const std::uint32_t bh = hash2(bi, bj, SALT_PARCEL);
                const float sx = (static_cast<float>(bi) + 0.15f + 0.7f * unit(bh)) * block;
                const float sz = (static_cast<float>(bj) + 0.15f + 0.7f * unit(rehash(bh, 1))) * block;
                if (sx < -block || sz < -block || sx > terrain_.width_m() + block || sz > terrain_.depth_m() + block) continue;
                const int tx = std::clamp(static_cast<int>(sx / s), 0, H.field_angle.w - 1);
                const int tz = std::clamp(static_cast<int>(sz / s), 0, H.field_angle.h - 1);
                const float ang = static_cast<float>(H.field_angle.at(tx, tz)) * (PI / 256.f) + (unit(rehash(bh, 2)) - 0.5f) * 0.25f;
                const float ca = std::cos(ang), sa = std::sin(ang);
                const int n = static_cast<int>(block * 1.6f / sp);
                for (int vj = -n; vj <= n; ++vj) {
                    for (int ui = -n; ui <= n; ++ui) {
                        const float u = static_cast<float>(ui) * sp, v = static_cast<float>(vj) * sp;
                        const float px = sx + u * ca - v * sa;
                        const float pz = sz + u * sa + v * ca;
                        if (px < x0 || px >= x1 || pz < z0 || pz >= z1) continue;
                        if (px < 0 || pz < 0 || px >= terrain_.width_m() || pz >= terrain_.depth_m()) continue;
                        const ParcelInfo P = parcel_at(px, pz, block, strip, H.field_angle, s);
                        if (P.block_hash != bh || P.block_edge < LANE_HALF_WIDTH * fscale + sp * 0.5f) continue;
                        const float cult = base(H.cultivated, P.cx, P.cz);
                        if (unit(P.parcel_hash) >= cult) continue;
                        const int ci = std::clamp(static_cast<int>(P.cz / s), 0, H.crop.h - 1) * H.crop.w + std::clamp(static_cast<int>(P.cx / s), 0, H.crop.w - 1);
                        const std::uint8_t cb = H.crop[static_cast<std::size_t>(ci)];
                        const int cropk = unit(rehash(P.parcel_hash, 5)) < 0.62f ? (cb & 15) : (cb >> 4);
                        const std::uint32_t th = hash2(static_cast<std::int32_t>(px * 8.f), static_cast<std::int32_t>(pz * 8.f), SALT_FIELD_ORCHARD);
                        const bool edge = std::fabs(P.v) > P.width * 0.5f - sp * 0.6f || std::fabs(P.u) > P.length * 0.5f - sp * 0.6f;
                        int species = -1;
                        float sz_mul = 1.f;
                        if (!edge && (cropk == CROP_OLIVE || cropk == CROP_ORCHARD)) {
                            species = cropk == CROP_OLIVE ? SP_OLIVE : SP_BROADLEAF;
                            sz_mul = cropk == CROP_OLIVE ? 0.8f : 0.5f;
                        } else if (level <= 1 && edge && std::fabs(P.v) > P.width * 0.5f - sp * 0.6f) {
                            // a hedge runs the whole length of a field's side, or not at all
                            const std::uint32_t eh = rehash(P.parcel_hash, P.v > 0.f ? 11U : 12U);
                            if (unit(eh) < human_params_.hedgerows * 0.3f && unit(th) < 0.85f) {
                                const float T = base(E.temperature, px, pz);
                                const float pick = unit(rehash(eh, 1));
                                species = (mediterranean && T > 12.f) ? (pick < 0.2f ? SP_CYPRESS : (pick < 0.7f ? SP_BROADLEAF : SP_OLIVE))
                                                                       : (pick < 0.7f ? SP_BROADLEAF : SP_POPLAR);
                                sz_mul = 0.75f;
                            }
                        }
                        if (species < 0) continue;
                        if (water_at(px, pz)) continue;
                        if (level == 0 && occupied(px, pz, 2.f)) continue;
                        const float size = archetype_info(species).footprint * sz_mul * scatter_params_.tree_size * (0.85f + 0.3f * unit(rehash(th, 2))) * scale;
                        Rgb col = jitter(hex(cropk == CROP_ORCHARD && species == SP_BROADLEAF ? 0x6c9a3a : SPECIES_COLOUR[species]), rehash(th, 3), 0.1f);
                        push_instance(out[static_cast<std::size_t>(A_TREE_FIRST + species)], px, terrain_.height_at(px, pz), pz, unit(rehash(th, 4)) * 6.28f, size,
                            size * (0.9f + 0.2f * unit(rehash(th, 5))), size, species, unit(rehash(th, 7)), scale, col, temp_code(base(E.temperature, px, pz)));
                        ++count;
                    }
                }
            }
        }
    }

    // --- boulders on rocky ground ---
    if (level <= 4 && scatter_params_.rocks > 0.f) {
        const float sp = 26.f * scale;
        for (int gj = static_cast<int>(std::floor(z0 / sp)); gj <= static_cast<int>(std::floor(z1 / sp)); ++gj) {
            for (int gi = static_cast<int>(std::floor(x0 / sp)); gi <= static_cast<int>(std::floor(x1 / sp)); ++gi) {
                const std::uint32_t h = hash2(gi, gj, SALT_ROCK ^ lsalt);
                const float px = (static_cast<float>(gi) + unit(h)) * sp, pz = (static_cast<float>(gj) + unit(rehash(h, 1))) * sp;
                if (px < x0 || px >= x1 || pz < z0 || pz >= z1 || px >= terrain_.width_m() || pz >= terrain_.depth_m()) continue;
                const float rock = base(E.rock, px, pz);
                if (unit(rehash(h, 2)) >= rock * rock * scatter_params_.rocks * 0.7f) continue;
                if (water_at(px, pz)) continue;
                const float size = (3.f + 6.f * unit(rehash(h, 3))) * scale;
                const float g = 0.5f + 0.15f * unit(rehash(h, 4));
                push_instance(out[A_ROCK], px, terrain_.height_at(px, pz) - size * 0.1f, pz, unit(rehash(h, 5)) * 6.28f, size, size * (0.6f + 0.5f * unit(rehash(h, 6))), size, 0,
                    unit(rehash(h, 7)), scale, { g * 1.02f, g, g * 0.95f }, 0.f);
                ++count;
            }
        }
    }

    // --- buildings (aggregated per level) ---
    {
        const auto& reps = building_levels_[static_cast<std::size_t>(level)];
        const float bscale = scatter_params_.building_scale;
        for (const Rep& b : reps) {
            if (b.x < x0 || b.x >= x1 || b.z < z0 || b.z >= z1) continue;
            const int a = A_BUILDING_FIRST + b.kind;
            const float sw = b.width * bscale * scale, sd = b.depth * bscale * scale;
            const float sy = (b.kind == B_WALL ? 6.f : (b.kind == B_PIER ? 3.f : std::min(b.width, 14.f))) * bscale * scale;
            float y = terrain_.height_at(b.x, b.z);
            if (b.kind == B_PIER) {
                y = terrain_params_.sea_level;
            } else {
                // sit on the lowest corner so slopes don't leave buildings floating
                const float c = std::cos(b.angle), sn = std::sin(b.angle);
                for (int k = 0; k < 4; ++k) {
                    const float ux = ((k & 1) ? 0.5f : -0.5f) * sw, uz = ((k & 2) ? 0.5f : -0.5f) * sd;
                    y = std::min(y, terrain_.height_at(b.x + ux * c - uz * sn, b.z + ux * sn + uz * c));
                }
            }
            const float T = base(E.temperature, b.x, b.z);
            const float AI = base(E.aridity, b.x, b.z);
            Rgb roof, wall;
            const std::uint32_t h = b.hash;
            if (state_.era >= 3.2f && unit(rehash(h, 20)) < 0.35f) {
                roof = jitter(hex(0x5e6168), rehash(h, 21), 0.12f);
            } else if (T > 19.f && AI > 0.9f) {
                roof = jitter(hex(unit(rehash(h, 22)) < 0.5f ? 0xb39a5c : 0x8a8f94), rehash(h, 21), 0.15f);
            } else if (AI < 0.3f) {
                roof = jitter(hex(0xc2a079), rehash(h, 21), 0.1f);
            } else if (T > 11.5f || mediterranean) {
                const int pal[5] = { 0xb5553c, 0xc46a43, 0xa8493a, 0xcf7a4c, 0x9c5a48 };
                roof = jitter(hex(pal[rehash(h, 23) % 5U]), rehash(h, 21), 0.12f);
            } else if (T > 5.f) {
                const int pal[4] = { 0x7a3b2e, 0x5c4a42, 0x6b6b70, 0x8a4a34 };
                roof = jitter(hex(pal[rehash(h, 23) % 4U]), rehash(h, 21), 0.12f);
            } else {
                const int pal[3] = { 0x4a4a50, 0x3e4a44, 0x5a3a32 };
                roof = jitter(hex(pal[rehash(h, 23) % 3U]), rehash(h, 21), 0.12f);
            }
            if (b.kind == B_CHURCH && T > 11.5f) roof = jitter(hex(0x8a4a3a), rehash(h, 24), 0.1f);
            if (AI < 0.3f) wall = jitter(hex(0xcfae82), rehash(h, 25), 0.08f);
            else if (T > 11.5f || mediterranean) {
                const int pal[4] = { 0xf0e8d6, 0xe8d8b2, 0xf3efe6, 0xdcc9a2 };
                wall = jitter(hex(pal[rehash(h, 26) % 4U]), rehash(h, 25), 0.05f);
            } else {
                const int pal[4] = { 0xd9ccb2, 0xc9a27e, 0xe2dccd, 0xb07a5c };
                wall = jitter(hex(pal[rehash(h, 26) % 4U]), rehash(h, 25), 0.05f);
            }
            push_instance(out[static_cast<std::size_t>(a)], b.x, y, b.z, b.angle, sw, sy, sd, b.kind, unit(rehash(h, 27)), scale, roof, b.lit, wall,
                temp_code(T));
            ++count;
            // smoke: factories always, houses in the cold months (the shader hides it otherwise)
            if (level <= 2 && scatter_params_.smoke > 0.f) {
                const bool factory = b.kind == B_FACTORY;
                const bool house = (b.kind == B_HOUSE || b.kind == B_TOWNHOUSE || b.kind == B_COTTAGE) && unit(rehash(h, 30)) < 0.22f * scatter_params_.smoke;
                if (factory || house) {
                    const float c = std::cos(b.angle), sn = std::sin(b.angle);
                    const float lx = factory ? 0.35f * sw : 0.28f * sw, lz = factory ? 0.3f * sd : 0.1f * sd;
                    const float top = factory ? 1.5f * sy : 1.2f * sy;
                    const int puffs = factory ? 6 : 3;
                    for (int q = 0; q < puffs; ++q) {
                        push_instance(out[A_SMOKE], b.x + lx * c - lz * sn, y + top, b.z + lx * sn + lz * c, 0.f, (factory ? 9.f : 4.f) * scale * scatter_params_.smoke,
                            (factory ? 8.f : 3.5f) * scale, (factory ? 9.f : 4.f) * scale * scatter_params_.smoke, factory ? 1 : 0, unit(rehash(h, 31)), scale,
                            factory ? Rgb{ 0.55f, 0.55f, 0.56f } : Rgb{ 0.85f, 0.85f, 0.86f }, static_cast<float>(q) / static_cast<float>(puffs));
                        ++count;
                    }
                }
            }
        }
    }

    // --- bridges and mines ---
    if (level <= 3) {
        for (const Bridge& br : network_.bridges) {
            if (br.x < x0 || br.x >= x1 || br.z < z0 || br.z >= z1) continue;
            const float y = std::max(terrain_.height_at(br.x, br.z), 0.f) + 1.f;
            const float wdt = (br.route_kind == ROUTE_RAIL ? 7.f : 8.f) * std::max(1.f, scale * 0.5f);
            const Rgb material = state_.era >= 3.f && br.route_kind == ROUTE_RAIL ? Rgb{ 0.36f, 0.36f, 0.4f } : Rgb{ 0.78f, 0.72f, 0.62f };
            push_instance(out[br.route_kind == ROUTE_RAIL ? A_BRIDGE_RAIL : A_BRIDGE_ROAD], br.x, y, br.z, br.angle, br.length, 6.f * std::max(1.f, scale * 0.5f), wdt,
                0, 0.f, scale, material, 0.f);
            ++count;
        }
    }
    if (level <= 5) {
        for (const Mine& m : network_.mines) {
            if (m.x < x0 || m.x >= x1 || m.z < z0 || m.z >= z1) continue;
            const float sz = 28.f * m.size * scatter_params_.building_scale * scale;
            push_instance(out[A_BUILDING_FIRST + B_MINE], m.x, terrain_.height_at(m.x, m.z) - 1.f, m.z, m.angle, sz, sz, sz, B_MINE, 0.5f, scale, { 0.45f, 0.4f, 0.36f }, 0.2f,
                { 0.55f, 0.45f, 0.35f }, 0.f);
            ++count;
        }
    }

    // --- flocks on pasture ---
    if (level == 0 && scatter_params_.sheep > 0.f) {
        const float sp = 220.f;
        for (int gj = static_cast<int>(std::floor(z0 / sp)); gj <= static_cast<int>(std::floor(z1 / sp)); ++gj) {
            for (int gi = static_cast<int>(std::floor(x0 / sp)); gi <= static_cast<int>(std::floor(x1 / sp)); ++gi) {
                const std::uint32_t h = hash2(gi, gj, 0x5eebu);
                const float fx = (static_cast<float>(gi) + unit(h)) * sp, fz = (static_cast<float>(gj) + unit(rehash(h, 1))) * sp;
                if (fx < x0 || fx >= x1 || fz < z0 || fz >= z1 || fx >= terrain_.width_m() || fz >= terrain_.depth_m()) continue;
                if (unit(rehash(h, 2)) >= base(H.pasture, fx, fz) * scatter_params_.sheep * 0.6f) continue;
                const int n = 5 + static_cast<int>(rehash(h, 3) % 9U);
                for (int q = 0; q < n; ++q) {
                    const std::uint32_t qh = rehash(h, 10U + static_cast<std::uint32_t>(q));
                    const float a = unit(qh) * 6.28f, d = 12.f * std::sqrt(unit(rehash(qh, 1)));
                    const float px = fx + std::cos(a) * d, pz = fz + std::sin(a) * d;
                    if (water_at(px, pz)) continue;
                    push_instance(out[A_SHEEP], px, terrain_.height_at(px, pz), pz, unit(rehash(qh, 2)) * 6.28f, 1.6f, 1.4f, 1.6f, 0, unit(qh), 1.f, { 0.93f, 0.91f, 0.86f }, 0.f);
                    ++count;
                }
            }
        }
    }
    if (instance_count) *instance_count = count;
    return out;
}

PhysicalWorld::Ribbon PhysicalWorld::build_ribbon(int what) const {
    Ribbon rb;
    auto emit = [&](const std::vector<float>& xs, const std::vector<float>& zs, const std::vector<float>* levels, const std::vector<float>* widths, float width, int kind, float importance) {
        const std::size_t n = xs.size();
        if (n < 2) return;
        const int base_index = static_cast<int>(rb.pos.size() / 3);
        float dist = 0.f;
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t a = i == 0 ? 0 : i - 1, b = i + 1 < n ? i + 1 : n - 1;
            float dx = xs[b] - xs[a], dz = zs[b] - zs[a];
            const float l = std::max(1e-4f, std::sqrt(dx * dx + dz * dz));
            dx /= l;
            dz /= l;
            if (i > 0) dist += std::hypot(xs[i] - xs[i - 1], zs[i] - zs[i - 1]);
            const float y = levels ? (*levels)[i] : 0.f;
            const float wv = widths ? (*widths)[i] : width;
            for (int side = -1; side <= 1; side += 2) {
                rb.pos.insert(rb.pos.end(), { xs[i], y, zs[i] });
                rb.side.insert(rb.side.end(), { -dz, dx, static_cast<float>(side), 0.f });
                rb.data.insert(rb.data.end(), { wv, dist, static_cast<float>(kind), importance });
            }
            if (i + 1 < n) {
                const int v = base_index + static_cast<int>(i) * 2;
                rb.idx.insert(rb.idx.end(), { v, v + 2, v + 1, v + 1, v + 2, v + 3 });
            }
        }
    };
    if (what == 0) {
        for (const River& rv : terrain_.rivers)
            if (rv.visible) emit(rv.x, rv.z, &rv.level, &rv.width, 0.f, 0, rv.flow.back());
    } else if (what == 3) {
        // town streets, as far as the town is built
        std::vector<float> xs, zs;
        for (const Settlement& S : human_.settlements) {
            if (S.built == 0) continue;
            const float reach = S.radius + 15.f;
            for (const Street& st : S.streets) {
                if (st.road) continue;
                xs.clear();
                zs.clear();
                for (std::size_t i = 0; i < st.x.size() && st.rank[i] < reach; ++i) {
                    xs.push_back(st.x[i]);
                    zs.push_back(st.z[i]);
                }
                emit(xs, zs, nullptr, nullptr, st.width, ROUTE_STREET_KIND + st.level, S.population);
            }
        }
    } else {
        for (const Route& r : network_.routes) {
            if (r.kind == ROUTE_SEA) continue;
            if (what != (r.kind == ROUTE_RAIL ? 2 : (r.kind == ROUTE_TRACK ? 4 : 1))) continue;
            const float width = r.kind == ROUTE_HIGHWAY ? 12.f : (r.kind == ROUTE_ROAD ? 6.f : (r.kind == ROUTE_RAIL ? 5.f : 3.5f));
            emit(r.x, r.z, nullptr, nullptr, width, r.kind, r.importance);
        }
    }
    return rb;
}

std::vector<std::tuple<int, int, PhysicalWorld::Ribbon>> PhysicalWorld::tile_ribbon(const Ribbon& rb, float tile) {
    // each segment (two triangles) goes to the tile holding its first point
    const std::size_t segs = rb.idx.size() / 6;
    std::vector<std::tuple<int, int, std::size_t>> order(segs);
    for (std::size_t s = 0; s < segs; ++s) {
        const auto v = static_cast<std::size_t>(rb.idx[s * 6]);
        order[s] = { static_cast<int>(std::floor(rb.pos[v * 3] / tile)), static_cast<int>(std::floor(rb.pos[v * 3 + 2] / tile)), s };
    }
    std::sort(order.begin(), order.end());
    std::vector<std::tuple<int, int, Ribbon>> out;
    std::vector<int> local(rb.pos.size() / 3, -1);
    std::vector<std::size_t> used;
    for (std::size_t i = 0; i < segs;) {
        const int tx = std::get<0>(order[i]), tz = std::get<1>(order[i]);
        Ribbon part;
        for (; i < segs && std::get<0>(order[i]) == tx && std::get<1>(order[i]) == tz; ++i) {
            for (std::size_t k = 0; k < 6; ++k) {
                const auto v = static_cast<std::size_t>(rb.idx[std::get<2>(order[i]) * 6 + k]);
                if (local[v] < 0) {
                    local[v] = static_cast<int>(part.pos.size() / 3);
                    used.push_back(v);
                    part.pos.insert(part.pos.end(), rb.pos.begin() + static_cast<std::ptrdiff_t>(v * 3), rb.pos.begin() + static_cast<std::ptrdiff_t>(v * 3 + 3));
                    part.side.insert(part.side.end(), rb.side.begin() + static_cast<std::ptrdiff_t>(v * 4), rb.side.begin() + static_cast<std::ptrdiff_t>(v * 4 + 4));
                    part.data.insert(part.data.end(), rb.data.begin() + static_cast<std::ptrdiff_t>(v * 4), rb.data.begin() + static_cast<std::ptrdiff_t>(v * 4 + 4));
                }
                part.idx.push_back(local[v]);
            }
        }
        for (const std::size_t v : used) local[v] = -1;
        used.clear();
        out.emplace_back(tx, tz, std::move(part));
    }
    return out;
}

std::vector<float> PhysicalWorld::sample_instance(int archetype) const {
    std::vector<float> buf;
    const float s = archetype_info(archetype).footprint;
    if (archetype < A_BUILDING_FIRST) {
        push_instance(buf, 0.f, 0.f, 0.f, 0.f, s, s, s, archetype, 0.5f, 1.f, hex(SPECIES_COLOUR[archetype]), temp_code(15.f));
    } else if (archetype < A_BUILDING_FIRST + B_COUNT) {
        push_instance(buf, 0.f, 0.f, 0.f, 0.f, s, s * 0.8f, s * 0.8f, archetype - A_BUILDING_FIRST, 0.5f, 1.f, hex(0xb5523b), 0.f, hex(0xd9ccb2), temp_code(15.f));
    } else {
        push_instance(buf, 0.f, 0.f, 0.f, 0.f, s, s, s, 0, 0.5f, 1.f, hex(0x8a8a86), 0.f, hex(0xd9ccb2), 0.f);
    }
    return buf;
}

std::vector<std::vector<float>> PhysicalWorld::traffic(double t, int level, float x0, float z0, float x1, float z1, int* count) const {
    std::vector<std::vector<float>> out(A_COUNT);
    int n = 0;
    const float busy = state_.traffic;
    if (busy <= 0.f || terrain_.height.empty()) {
        if (count) *count = 0;
        return out;
    }
    const float scale = static_cast<float>(1 << std::clamp(level, 0, MAX_LEVEL));
    for (std::size_t ri = 0; ri < network_.routes.size(); ++ri) {
        const Route& r = network_.routes[ri];
        if (r.x.size() < 2) continue;
        if (level > 2 && r.kind != ROUTE_SEA && r.kind != ROUTE_RAIL) continue; // carts vanish before they would crowd the roads
        if (r.kind == ROUTE_TRACK && busy < 0.6f) continue;
        const auto& box = route_box_[ri];
        if (box[0] > x1 || box[2] < x0 || box[1] > z1 || box[3] < z0) continue;
        const std::vector<float>& cum = route_cum_[ri];
        const float L = cum.back();
        if (L < 200.f) continue;
        int movers;
        float speed, size;
        int arche;
        if (r.kind == ROUTE_SEA) {
            movers = static_cast<int>(busy * L / 9000.f + 0.5f);
            speed = 7.f;
            size = 30.f * std::max(1.f, scale * 0.5f);
            arche = A_SHIP;
        } else if (r.kind == ROUTE_RAIL) {
            movers = L > 4000.f ? static_cast<int>(busy * 1.5f + 0.5f) : 0;
            speed = 24.f;
            size = 16.f * scale;
            arche = A_TRAIN;
        } else {
            movers = static_cast<int>(busy * L / (r.kind == ROUTE_TRACK ? 500.f : 150.f) + 0.3f);
            speed = 2.5f;
            size = 6.f * scale;
            arche = A_CART;
        }
        for (int m = 0; m < movers; ++m) {
            const std::uint32_t h = hash2(static_cast<int>(ri), m, SALT_TRAFFIC);
            const int cars = arche == A_TRAIN ? 6 : 1;
            for (int c = 0; c < cars; ++c) {
                double sd = std::fmod(unit(h) * 2.0 * L + speed * (0.8 + 0.4 * unit(rehash(h, 1))) * t, 2.0 * L);
                const bool back = sd > L;
                float sdist = static_cast<float>(back ? 2.0 * L - sd : sd);
                sdist += (back ? 1.f : -1.f) * static_cast<float>(c) * size * 1.1f;
                sdist = std::clamp(sdist, 0.f, L);
                const std::size_t k = static_cast<std::size_t>(std::upper_bound(cum.begin(), cum.end(), sdist) - cum.begin());
                const std::size_t i1 = std::clamp<std::size_t>(k, 1, cum.size() - 1), i0 = i1 - 1;
                const float f = (sdist - cum[i0]) / std::max(1e-3f, cum[i1] - cum[i0]);
                const float x = r.x[i0] + (r.x[i1] - r.x[i0]) * f, z = r.z[i0] + (r.z[i1] - r.z[i0]) * f;
                if (x < x0 || x > x1 || z < z0 || z > z1) continue;
                float ang = std::atan2(r.z[i1] - r.z[i0], r.x[i1] - r.x[i0]);
                if (back) ang += PI;
                const float side = (r.kind == ROUTE_SEA || r.kind == ROUTE_RAIL) ? 0.f : (back ? -1.5f : 1.5f);
                const float px = x - std::sin(ang) * side, pz = z + std::cos(ang) * side;
                const float y = arche == A_SHIP ? terrain_params_.sea_level : terrain_.height_at(px, pz);
                Rgb col = arche == A_SHIP ? jitter(hex(0xefe8d8), rehash(h, 2), 0.08f)
                                          : (arche == A_TRAIN ? (c == 0 ? hex(0x2f3338) : jitter(hex(0x7a3b2e), rehash(h, static_cast<std::uint32_t>(c)), 0.2f))
                                                              : jitter(hex(0xc9b07a), rehash(h, 2), 0.2f));
                push_instance(out[static_cast<std::size_t>(arche)], px, y, pz, ang, size, size * (arche == A_SHIP ? 1.f : 0.8f), size * (arche == A_TRAIN ? 0.45f : 0.6f), c, unit(h), scale, col, 0.f);
                ++n;
            }
        }
    }
    if (count) *count = n;
    return out;
}

void PhysicalWorld::ground_layers(std::vector<std::uint8_t>& a, std::vector<std::uint8_t>& b, std::vector<std::uint8_t>& c) const {
    const std::size_t n = terrain_.source.size();
    a.resize(n * 4);
    b.resize(n * 4);
    c.resize(n * 4);
    auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    const Human& H = human_;
    const Ecology& E = ecology_;
    for (std::size_t i = 0; i < n; ++i) {
        a[i * 4 + 0] = q(H.cultivated.empty() ? 0.f : H.cultivated[i]);
        a[i * 4 + 1] = q(H.forest.empty() ? 0.f : H.forest[i]);
        a[i * 4 + 2] = q(H.urban.empty() ? 0.f : H.urban[i]);
        a[i * 4 + 3] = q(H.pasture.empty() ? 0.f : H.pasture[i]);
        b[i * 4 + 0] = q((E.temperature[i] + 25.f) / 60.f);
        b[i * 4 + 1] = q(E.aridity[i] * 0.5f);
        b[i * 4 + 2] = q(E.wetness[i]);
        b[i * 4 + 3] = q(E.rock[i]);
        c[i * 4 + 0] = H.crop.empty() ? 0 : H.crop[i];
        c[i * 4 + 1] = H.field_angle.empty() ? 0 : H.field_angle[i];
        const int l = H.locations.id.empty() ? -1 : H.locations.id[i];
        c[i * 4 + 2] = l < 0 ? 0 : static_cast<std::uint8_t>(1 + (hash_u32(static_cast<std::uint32_t>(l)) % 254U));
        c[i * 4 + 3] = q(H.access.empty() ? 1.f : H.access[i] / 8.f);
    }
}

std::vector<std::string> PhysicalWorld::debug_layer_names() const {
    return { "relief", "slope", "drainage", "temperature", "aridity", "wetness", "rock", "forest_potential", "forest", "farm_suitability",
        "cultivated", "pasture", "urban", "access", "locations", "crops", "land_use" };
}

std::vector<float> PhysicalWorld::debug_layer(const std::string& name, int w, int h) const {
    std::vector<float> rgb(static_cast<std::size_t>(w) * h * 3, 0.f);
    const float sx = terrain_.width_m() / static_cast<float>(w), sz = terrain_.depth_m() / static_cast<float>(h);
    const Ecology& E = ecology_;
    const Human& H = human_;
    parallel_rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float px = (static_cast<float>(x) + 0.5f) * sx, pz = (static_cast<float>(y) + 0.5f) * sz;
            const int bi = std::clamp(static_cast<int>(pz / terrain_.spacing), 0, terrain_.source.h - 1) * terrain_.source.w + std::clamp(static_cast<int>(px / terrain_.spacing), 0, terrain_.source.w - 1);
            const std::size_t i = static_cast<std::size_t>(bi);
            const bool water = terrain_.water_kind[i] != WATER_NONE;
            const float ht = terrain_.height_at(px, pz);
            // a hillshade under every layer so it reads as a map
            const float gx = terrain_.height_at(px + sx, pz) - terrain_.height_at(px - sx, pz);
            const float gz = terrain_.height_at(px, pz + sz) - terrain_.height_at(px, pz - sz);
            const float shade = saturate(0.75f + (-gx - gz) / (4.f * sx));
            float r = 0, g = 0, b = 0;
            auto ramp = [&](float v) {
                v = saturate(v);
                r = saturate(1.5f * v - 0.2f);
                g = saturate(1.6f * v * (1.3f - v) + 0.1f);
                b = saturate(0.9f - 1.4f * v);
            };
            if (name == "relief") {
                if (water) {
                    const float d = saturate(-ht / 600.f);
                    r = 0.2f - 0.1f * d;
                    g = 0.42f - 0.2f * d;
                    b = 0.6f - 0.2f * d;
                } else {
                    const float v = saturate(ht / 2800.f);
                    r = 0.35f + 0.5f * v;
                    g = 0.5f + 0.3f * v;
                    b = 0.3f + 0.55f * v;
                }
            } else if (name == "slope") ramp(E.slope[i] / 1.2f);
            else if (name == "drainage") {
                const float v = saturate(std::log10(terrain_.drainage_km2[i] + 0.001f) / 4.f + 0.25f);
                r = 0.1f;
                g = 0.2f + 0.5f * v;
                b = 0.3f + 0.7f * v;
            } else if (name == "temperature") ramp((E.temperature[i] + 5.f) / 30.f);
            else if (name == "aridity") ramp(E.aridity[i] / 2.f);
            else if (name == "wetness") ramp(E.wetness[i]);
            else if (name == "rock") ramp(E.rock[i]);
            else if (name == "forest_potential") ramp(E.forest_potential[i]);
            else if (name == "forest") ramp(H.forest[i]);
            else if (name == "farm_suitability") ramp(H.farm_suit[i]);
            else if (name == "cultivated") ramp(H.cultivated[i]);
            else if (name == "pasture") ramp(H.pasture[i]);
            else if (name == "urban") ramp(H.urban[i]);
            else if (name == "access") ramp(1.f - H.access[i] / 6.f);
            else if (name == "locations") {
                const int l = H.locations.id[i];
                const std::uint32_t hh = hash_u32(static_cast<std::uint32_t>(l + 7));
                r = l < 0 ? 0.2f : 0.35f + 0.6f * unit(hh);
                g = l < 0 ? 0.3f : 0.35f + 0.6f * unit(rehash(hh, 1));
                b = l < 0 ? 0.5f : 0.35f + 0.6f * unit(rehash(hh, 2));
            } else if (name == "crops") {
                static const int pal[CROP_COUNT] = { 0xd9b84a, 0xc9c27a, 0x6a3a5a, 0x7c8c5a, 0x5a8a3a, 0x8aa84a, 0x3aa87a, 0xe8e0d0, 0x9ab85a, 0xc8a83a, 0x4ab84a, 0x2a7a4a };
                const Rgb c = hex(pal[H.crop[i] & 15]);
                const float cu = H.cultivated[i];
                r = lerp(0.3f, c.r, cu);
                g = lerp(0.3f, c.g, cu);
                b = lerp(0.3f, c.b, cu);
            } else if (name == "land_use") {
                const float cu = H.cultivated[i], fo = H.forest[i], ur = H.urban[i], pa = H.pasture[i];
                r = 0.55f + 0.35f * cu - 0.3f * fo + 0.2f * ur - 0.1f * pa;
                g = 0.6f + 0.2f * cu - 0.1f * fo + 0.1f * pa;
                b = 0.4f - 0.2f * cu - 0.2f * fo + 0.3f * ur;
            }
            if (water && name != "relief" && name != "drainage") {
                r = 0.25f;
                g = 0.4f;
                b = 0.55f;
            }
            const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 3;
            rgb[o] = r * shade;
            rgb[o + 1] = g * shade;
            rgb[o + 2] = b * shade;
        }
    });
    // rivers and roads on top
    auto plot = [&](float px, float pz, float r, float g, float b) {
        const int x = static_cast<int>(px / sx), y = static_cast<int>(pz / sz);
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 3;
        rgb[o] = r;
        rgb[o + 1] = g;
        rgb[o + 2] = b;
    };
    for (const River& rv : terrain_.rivers)
        if (rv.visible)
            for (std::size_t i = 0; i < rv.x.size(); ++i) plot(rv.x[i], rv.z[i], 0.15f, 0.45f, 0.85f);
    for (const Route& r : network_.routes) {
        if (r.kind == ROUTE_SEA) continue;
        for (std::size_t i = 0; i < r.x.size(); ++i) plot(r.x[i], r.z[i], r.kind == ROUTE_RAIL ? 0.1f : 0.95f, r.kind == ROUTE_RAIL ? 0.1f : 0.85f, r.kind == ROUTE_RAIL ? 0.1f : 0.5f);
    }
    for (const Settlement& st : human_.settlements)
        for (int q = 0; q < st.built; ++q) plot(st.plots[static_cast<std::size_t>(q)].x, st.plots[static_cast<std::size_t>(q)].z, 0.85f, 0.3f, 0.2f);
    return rgb;
}

std::vector<std::pair<std::string, std::string>> PhysicalWorld::inspect(float x, float z) const {
    std::vector<std::pair<std::string, std::string>> out;
    if (terrain_.height.empty() || x < 0 || z < 0 || x >= terrain_.width_m() || z >= terrain_.depth_m()) return out;
    auto fmt = [](const char* f, double v) {
        char buf[64];
        std::snprintf(buf, sizeof buf, f, v);
        return std::string(buf);
    };
    const float s = terrain_.spacing;
    const std::size_t i = static_cast<std::size_t>(std::clamp(static_cast<int>(z / s), 0, terrain_.source.h - 1)) * terrain_.source.w + std::clamp(static_cast<int>(x / s), 0, terrain_.source.w - 1);
    const Ecology& E = ecology_;
    const Human& H = human_;
    const int loc = H.locations.id[i];
    out.emplace_back("position", fmt("%.0f m E", x) + fmt(", %.0f m S", z));
    out.emplace_back("height", fmt("%.1f m", terrain_.height_at(x, z)) + fmt(" (measured %.0f m)", terrain_.source[i]));
    out.emplace_back("slope", fmt("%.1f deg", std::atan(terrain_.slope_at(x, z)) * 180.0 / PI));
    out.emplace_back("drains", fmt("%.2f km2 upstream", terrain_.drainage_km2[i]));
    out.emplace_back("climate", fmt("%.1f C", E.temperature[i]) + fmt(", %.0f mm/yr", E.precipitation[i]) + fmt(", aridity index %.2f", E.aridity[i]));
    out.emplace_back("wetness / rock", fmt("%.2f", E.wetness[i]) + fmt(" / %.2f", E.rock[i]));
    if (loc >= 0 && static_cast<std::size_t>(loc) < state_.locations.size()) {
        const auto& L = state_.locations[static_cast<std::size_t>(loc)];
        out.emplace_back("location", fmt("#%.0f", loc) + fmt(": %.0f people", L.population) + fmt(", %.0f km2", H.locations.land_km2[static_cast<std::size_t>(loc)]));
        out.emplace_back("location state", fmt("agriculture %.2f", L.agriculture) + fmt(", forestry %.2f", L.forestry) + fmt(", industry %.2f", L.industry) + fmt(", wealth %.2f", L.wealth));
    } else {
        out.emplace_back("location", "none (water)");
    }
    out.emplace_back("land use", fmt("fields %.2f", H.cultivated[i]) + fmt(", pasture %.2f", H.pasture[i]) + fmt(", forest %.2f", H.forest[i]) + fmt(", built %.2f", H.urban[i]));
    out.emplace_back("farm suitability", fmt("%.2f", H.farm_suit[i]) + fmt(" (access %.2f h from a settlement)", H.access[i]));
    // why the ground looks as it does
    std::string why;
    if (terrain_.water_kind[i] == WATER_SEA) why = "sea";
    else if (terrain_.water_kind[i] == WATER_LAKE) why = "a lake (a flat basin in the measured heights)";
    else if (H.urban[i] > 0.4f) why = "built up: houses of a settlement stand here";
    else if (H.cultivated[i] > 0.5f) why = "farmed: within the best land this location's people need (suitability x nearness)";
    else if (H.pasture[i] > 0.5f) why = "grazed: next-best land after the fields, by the location's herds";
    else if (H.forest[i] > 0.4f) why = "forest: climate supports it and it is far enough from people to stand";
    else if (E.forest_potential[i] > 0.4f) why = "cleared woodland: forest could grow, but it is within the cut nearest settlements";
    else if (E.rock[i] > 0.5f) why = "bare rock: too steep or above the treeline";
    else if (E.aridity[i] < 0.35f) why = "open scrub: too dry for forest";
    else why = "open country";
    out.emplace_back("why", why);
    const auto w = species_weights(E.temperature[i], E.aridity[i], E.wetness[i], E.rock[i]);
    std::vector<std::pair<float, int>> sp;
    for (int k = 0; k < SP_COUNT; ++k) sp.emplace_back(w[static_cast<std::size_t>(k)], k);
    std::sort(sp.rbegin(), sp.rend());
    std::string trees;
    float total = 0.f;
    for (const auto& p : sp) total += p.first;
    for (int k = 0; k < 3 && total > 0.f; ++k) {
        if (k) trees += ", ";
        trees += archetype_info(sp[static_cast<std::size_t>(k)].second).name + fmt(" %.0f%%", 100.0 * sp[static_cast<std::size_t>(k)].first / total);
    }
    out.emplace_back("tree species here", trees);
    static const char* crops[CROP_COUNT] = { "grain", "barley", "vineyard", "olive grove", "orchard", "gardens", "rice", "cotton", "hay meadow", "maize", "sugar cane", "tea" };
    out.emplace_back("crops", std::string(crops[H.crop[i] & 15]) + " / " + crops[H.crop[i] >> 4]);
    float best = 1e30f;
    int bs = -1;
    for (std::size_t k = 0; k < H.settlements.size(); ++k) {
        const float d = std::hypot(H.settlements[k].x - x, H.settlements[k].z - z);
        if (d < best && H.settlements[k].built > 0) {
            best = d;
            bs = static_cast<int>(k);
        }
    }
    if (bs >= 0) {
        const Settlement& S = H.settlements[static_cast<std::size_t>(bs)];
        out.emplace_back("nearest settlement", (S.named ? S.name : std::string("village")) + fmt(", %.0f people", S.population) + fmt(", %.0f houses", S.built) +
            fmt(", %.1f km away", best / 1000.0));
    }
    return out;
}

std::uint64_t PhysicalWorld::content_hash() const {
    std::uint64_t h = FNV_BASIS;
    for (std::size_t i = 0; i < terrain_.height.size(); i += 97) h = fnv1a(h, &terrain_.height[i], 4);
    for (const auto& b : human_.buildings) h = fnv1a(h, &b, sizeof(float) * 5);
    for (const auto& r : network_.routes)
        if (!r.x.empty()) h = fnv1a(h, r.x.data(), r.x.size() * 4);
    for (const Grid<float>* g : { &human_.cultivated, &human_.forest, &human_.urban })
        for (std::size_t i = 0; i < g->size(); i += 31) h = fnv1a(h, &(*g)[i], 4);
    return h;
}

}
