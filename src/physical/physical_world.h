#pragma once

#include "ecology.h"
#include "human.h"
#include "meshgen.h"
#include "network.h"
#include "terrain.h"
#include "world_state.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace rota::physical {

// Generation runs as a chain of stages; changing an input dirties its stage and everything after.
enum Stage : int {
    STAGE_TERRAIN = 0,
    STAGE_ECOLOGY,
    STAGE_LOCATIONS,
    STAGE_SETTLEMENTS,
    STAGE_NETWORK,
    STAGE_LAYOUTS,
    STAGE_LAND_USE,
    STAGE_OBJECTS, // only the scattered objects (no field changes)
    STAGE_NONE     // render-only parameters
};

struct ScatterParams {
    float tree_spacing = 8.f;    // metres between tree sites at symbol level 0
    float tree_size = 1.f;
    float lone_trees = 0.035f;   // chance of a tree standing alone in open country
    float shrubs = 0.5f;
    float rocks = 0.5f;
    float building_scale = 1.f;
    float orchard_spacing = 7.f;
    float smoke = 1.f;
    float sheep = 0.6f;
};

// The mock simulation: per-location base values from the land, times the studio's multipliers.
struct SimParams {
    float density = 60.f;        // rural people per km2 of farmland
    float population = 1.f;      // multiplier
    float agriculture = 1.f;
    float forestry = 1.f;
    float infrastructure = 1.f;
    float industry = 0.f;        // added to every location
    float wealth = 1.f;
    float era = 1.f;
    float season = 0.45f;
    float traffic = 0.5f;
};

struct ParamDef {
    std::string key;
    std::string studio;
    std::string label;
    std::string low_text;
    std::string high_text;
    float min, max, def, step;
    int stage;
    float* ptr;
};

// World-space rectangle that changed in the last generate(), for selective re-rendering.
struct DirtyRect {
    float x0, z0, x1, z1;
};

class PhysicalWorld {
public:
    PhysicalWorld();
    PhysicalWorld(const PhysicalWorld&) = delete; // parameter defs point into this object
    PhysicalWorld& operator=(const PhysicalWorld&) = delete;

    // --- sources ---
    void load_heights(int w, int h, float spacing, std::vector<float> heights);
    void generate_procedural(const ProceduralParams& p);
    void add_inflow(float x, float z, float area_km2, const std::string& name);
    void set_places(std::vector<WorldState::Settlement> places);

    // --- parameters ---
    const std::vector<ParamDef>& params() const { return defs_; }
    bool set_param(const std::string& key, float value);
    float get_param(const std::string& key) const;
    void reset_params();
    std::uint32_t seed() const { return seed_; }
    void set_seed(std::uint32_t s);

    // --- the mock simulation ---
    const WorldState& state() const { return state_; }
    // Per-location override of the composed state (from the studio's location inspector).
    void set_location_override(int location, const WorldState::Location& values);
    void clear_location_overrides();

    // --- generation ---
    void generate();
    void mark_dirty(int stage) { dirty_ = std::min(dirty_, stage); }
    int dirty_stage() const { return dirty_; }
    const std::vector<std::pair<std::string, double>>& timings() const { return timings_; }
    const std::vector<DirtyRect>& dirty_rects() const { return dirty_rects_; }
    std::uint64_t content_hash() const; // sampled terrain, buildings, routes and land cover, for determinism checks
    std::uint32_t version(int stage) const { return versions_[static_cast<std::size_t>(stage)]; }

    // --- products ---
    const Terrain& terrain() const { return terrain_; }
    const Ecology& ecology() const { return ecology_; }
    const Human& human() const { return human_; }
    const Network& network() const { return network_; }

    // Object chunks: symbol level k places objects 2^k times larger and sparser.
    static constexpr int MAX_LEVEL = 9;
    float chunk_size(int level) const { return 512.f * static_cast<float>(1 << level); }
    // Instance buffers per archetype in Godot's MultiMesh layout without colours: 12 transform floats,
    // then custom = (id + hash fraction, symbol scale, packed colour a, packed colour b).
    static constexpr int INSTANCE_FLOATS = 16;
    std::vector<std::vector<float>> build_chunk(int level, int cx, int cz, int* instance_count) const;

    // Ribbons for rivers, roads and railways: one vertex stream per kind (see ribbon shaders).
    struct Ribbon {
        std::vector<float> pos;    // centre line xyz (y: water level for rivers, 0 otherwise)
        std::vector<float> side;   // unit side vector xz, and signed side in w
        std::vector<float> data;   // width_m, distance along, kind, importance
        std::vector<int> idx;
    };
    Ribbon build_ribbon(int what) const; // 0 rivers, 1 roads and highways, 2 railways, 3 town streets, 4 tracks
    // A ribbon cut into square tiles so each can be culled: (tile x, tile z, part), sorted by tile.
    static std::vector<std::tuple<int, int, Ribbon>> tile_ribbon(const Ribbon& rb, float tile);

    // Moving decorations at time t (seconds) inside [x0, x1] x [z0, z1]: ships, carts, trains, as symbols of the given level.
    std::vector<std::vector<float>> traffic(double t, int level, float x0, float z0, float x1, float z1, int* count) const;

    // One instance of an archetype at the origin, footprint-sized, in typical colours (for previews).
    std::vector<float> sample_instance(int archetype) const;

    // Ground layers as RGBA8 at base resolution (see terrain shader for the packing).
    void ground_layers(std::vector<std::uint8_t>& a, std::vector<std::uint8_t>& b, std::vector<std::uint8_t>& c) const;

    // Debugging and inspection.
    std::vector<std::string> debug_layer_names() const;
    std::vector<float> debug_layer(const std::string& name, int w, int h) const; // RGB in 0..1
    std::vector<std::pair<std::string, std::string>> inspect(float x, float z) const;

private:
    void define_params();
    void compose_state();
    void prepare_objects();
    // Where objects must be rebuilt: land use that moved, and settlements and routes that changed,
    // compared by identity so an added village doesn't shift every other one.
    struct SettlementMark {
        std::uint32_t id;
        std::uint64_t content;
        float x, z, r;
    };
    struct RouteMark {
        std::uint64_t id;
        std::vector<int> tiles;
    };
    std::vector<SettlementMark> settlement_marks() const;
    std::vector<RouteMark> route_marks() const;
    void diff_objects(const std::vector<SettlementMark>& settlements, const std::vector<RouteMark>& routes);

    std::uint32_t seed_ = 1;
    TerrainParams terrain_params_;
    ClimateParams climate_params_;
    HumanParams human_params_;
    NetworkParams network_params_;
    ScatterParams scatter_params_;
    SimParams sim_;
    float upsample_ = 2.f;
    std::vector<ParamDef> defs_;

    Terrain terrain_;
    Ecology ecology_;
    Human human_;
    Network network_;
    WorldState state_;
    std::vector<WorldState::Location> mock_base_;
    std::map<int, WorldState::Location> overrides_;
    std::vector<WorldState::Settlement> places_;

    int dirty_ = STAGE_TERRAIN;
    std::vector<std::pair<std::string, double>> timings_;
    std::vector<DirtyRect> dirty_rects_;
    std::uint32_t versions_[STAGE_NONE + 1] = {};

    // previous land use, to report what changed
    Grid<float> prev_cultivated_, prev_forest_, prev_urban_;
    std::vector<SettlementMark> prev_settlements_; // sorted by id
    std::vector<RouteMark> prev_routes_;           // sorted by id

    // buildings aggregated per symbol level, and an occupancy hash for keeping trees off them
    struct Rep {
        float x, z, angle, width, depth;
        int kind;
        std::uint32_t hash;
        int settlement;
        float lit;
    };
    std::vector<std::vector<Rep>> building_levels_;
    std::map<std::int64_t, std::vector<int>> building_bins_; // level-0 buildings by 64 m cell
    std::map<std::int64_t, std::vector<std::array<float, 3>>> road_bins_;
    // per route: distance along it at each point, and its bounding box (for traffic)
    std::vector<std::vector<float>> route_cum_;
    std::vector<std::array<float, 4>> route_box_;
};

}
