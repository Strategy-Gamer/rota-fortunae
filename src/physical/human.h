#pragma once

#include "core/grid.h"
#include "ecology.h"
#include "terrain.h"
#include "world_state.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rota::physical {

struct HumanParams {
    float location_km2 = 420.f;        // size of a mock location (the sim's unit of land)
    float village_spacing = 2600.f;    // metres between village sites
    float people_per_village = 320.f;  // rural people per village before another is founded
    float hectares_per_person = 0.9f;  // cultivated land (with fallow) each person needs at medium agriculture
    float pasture_per_person = 0.35f;  // hectares of grazing per person
    float terracing = 0.6f;            // how steep farmers will terrace (0 flat land only)
    float access_scale = 3.f;          // how far (hours) farms reach from a settlement
    float house_spacing = 15.f;        // metres between house plots along a street
    float people_per_house = 6.f;
    float street_wander = 0.35f;       // 0 straight streets .. 1 winding lanes
    float garden_trees = 0.5f;         // trees among the houses
    float field_size = 1.f;            // scales field parcels
    float hedgerows = 0.3f;            // trees along field edges
};

// The renderer's partition of its region into locations, the unit the simulation describes.
// Borders follow travel cost, so they fall on ridges and rivers.
struct Locations {
    Grid<std::int32_t> id;  // base resolution; -1 over water
    std::vector<float> cx;  // seed, world metres
    std::vector<float> cz;
    std::vector<float> land_km2;
    std::vector<float> farm_potential; // sum of cultivation suitability, km2-equivalent

    int count() const { return static_cast<int>(cx.size()); }
    int at(float x, float z, float spacing) const {
        const int ix = static_cast<int>(x / spacing);
        const int iz = static_cast<int>(z / spacing);
        return id.inside(ix, iz) ? id.at(ix, iz) : -1;
    }
};

enum BuildingKind : int {
    B_COTTAGE = 0,
    B_HOUSE,
    B_TOWNHOUSE,
    B_VILLA,
    B_BARN,
    B_CHURCH,
    B_TOWER,
    B_WALL,
    B_WAREHOUSE,
    B_FACTORY,
    B_APARTMENT,
    B_WINDMILL,
    B_MINE,
    B_PIER,
    B_CRANE,
    B_TEMPLE,
    B_STATION,
    B_LIGHTHOUSE,
    B_COUNT
};

struct Plot {
    float x, z;          // world metres
    float angle;         // facing, radians about +y
    float width, depth;  // footprint, metres
    float centrality;    // rank: distance from the centre along streets, plus the shore toll (metres)
    std::uint32_t hash;
    std::uint8_t row;    // 0 fronts the street, 1 behind it
};

struct Street {
    std::vector<float> x, z;
    float width = 5.f;
    std::vector<float> rank;    // centrality at each point, as for plots
    int level = 0;              // 0 main, 1 side, 2 lane
    bool road = false;          // a network road through town (drawn with the roads)
};

struct Settlement {
    std::string name;
    float x = 0.f, z = 0.f;
    float population = 0.f;
    int location = -1;
    bool named = false;
    bool port = false;
    bool fortified = false;
    bool capital = false;
    float score = 0.f;           // site quality (villages)
    std::uint32_t seed = 0;
    float radius = 0.f;          // built-up radius at the current population
    std::vector<Street> streets; // grown for a radius larger than needed, so growth never re-lays them
    std::vector<Plot> plots;     // accepted plots in build order; the first `built` are standing
    int built = 0;
    float layout_radius = 0.f;   // radius the layout was grown for
    float port_x = 0.f, port_z = 0.f, port_angle = 0.f; // pier root on the shore
    bool has_port_site = false;
};

struct Building {
    float x, z, angle;
    float width, depth;
    int kind;
    int settlement;
    std::uint32_t hash;
    float lit; // share of windows lit at night
};

// Streets and plots by everything they depend on (site, size class, roads through town).
struct CachedLayout {
    std::vector<Street> streets;
    std::vector<Plot> plots;
};

// What laying out a settlement asks of the ground, so a region and the planet share one layout.
struct LayoutGround {
    std::function<bool(float, float)> street_ok; // a street may step here
    std::function<bool(float, float)> plot_ok;   // a house may stand here
    std::function<bool(float, float)> dry;       // not water (wall segments)
    std::function<float(float, float)> shore;    // metres to the sea
};

// Built-up radius of a settlement of this many people.
float settlement_radius(float population, const HumanParams& p, float era);

// Grows the settlement's streets and plots for its population, reusing a cached layout when `cached`
// finds its key; returns the key (0 when the settlement is too small to lay out).
std::uint64_t grow_layout(Settlement& S, const HumanParams& p, float era, const std::vector<std::vector<float>>& road_points,
    const std::vector<std::array<float, 4>>& road_box, const LayoutGround& g, const std::function<const CachedLayout*(std::uint64_t)>& cached);
// Appends what stands on a laid-out settlement's plots, its walls and its harbour.
void settlement_buildings(const Settlement& S, int index, float wealth, float industry, float era, const LayoutGround& g, std::vector<Building>& out);

struct Human {
    Locations locations;
    Grid<float> travel_cost;   // hours to cross a base cell
    Grid<float> sea_distance;  // metres to the nearest sea cell
    Grid<float> access;        // hours from the nearest settlement, discounted by its size
    Grid<float> farm_suit;     // 0..1 cultivation suitability
    std::vector<Settlement> settlements;
    std::vector<Building> buildings;

    // Land use at base resolution, in 0..1.
    Grid<float> cultivated;
    Grid<float> pasture;
    Grid<float> forest;
    Grid<float> urban;
    Grid<std::uint8_t> crop;        // primary crop class (low nibble) and secondary (high nibble)
    Grid<std::uint8_t> field_angle; // parcel orientation, 0..255 over pi

    void build_locations(const Terrain& t, const Ecology& e, const HumanParams& p, std::uint32_t seed);
    // Fills a state's locations and settlements with plausible values (the prototype's mock sim).
    void mock_state(const Terrain& t, WorldState& state, const std::vector<WorldState::Settlement>& named, float density) const;
    void build_settlements(const Terrain& t, const Ecology& e, const WorldState& s, const HumanParams& p, std::uint32_t seed);
    void build_layouts(const Terrain& t, const WorldState& s, const HumanParams& p, const std::vector<std::vector<float>>& road_points);
    void build_land_use(const Terrain& t, const Ecology& e, const WorldState& s, const HumanParams& p, std::uint32_t seed);

    double locations_ms = 0, settlements_ms = 0, layouts_ms = 0, land_use_ms = 0;

    // A settlement whose inputs didn't change keeps its exact layout. Clear it when the terrain changes.
    std::unordered_map<std::uint64_t, CachedLayout> layout_cache;
    int layouts_reused = 0;

    // Index of rows sorted by farm value within each location, cached between population changes.
    std::vector<std::vector<int>> farm_rank;
    std::vector<std::vector<int>> access_rank;
};

// Crop classes; the terrain shader draws each with its own colours through the year.
enum Crop : int {
    CROP_GRAIN = 0,
    CROP_BARLEY,
    CROP_VINEYARD,
    CROP_OLIVE,
    CROP_ORCHARD,
    CROP_GARDEN,
    CROP_RICE,
    CROP_COTTON,
    CROP_HAY,
    CROP_MAIZE,
    CROP_SUGARCANE,
    CROP_TEA,
    CROP_COUNT
};

// Primary crop (low nibble) and secondary (high nibble) for the climate, slope and access (hours) of a place.
std::uint8_t crop_pair(float T, float ai, float wet, float slope, float access, float era);

// Shared with the terrain shader: which field-block and parcel a world point falls in.
struct ParcelInfo {
    std::uint32_t block_hash;
    std::uint32_t parcel_hash;
    float cx, cz;          // parcel centre
    float u, v;            // position inside the parcel frame, metres from its centre
    float length, width;   // parcel extent along and across its rows
    float angle;
    float block_edge;      // metres to the field block's boundary, where a lane runs
};
// angle_at gives the field direction at a block's seed.
ParcelInfo parcel_at(float x, float z, float block_size, float strip_width, const std::function<std::uint8_t(float, float)>& angle_at);

}
