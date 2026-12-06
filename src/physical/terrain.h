#pragma once

#include "core/grid.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rota::physical {

struct TerrainParams {
    int upsample = 2;                  // fine samples per measured sample along each axis
    float lowland_smoothing = 1.f;     // smooths whole-metre quantisation steps out of plains
    float detail_amount = 0.35f;       // made-up relief, as a fraction of the local measured relief
    float detail_wavelength = 420.f;   // metres
    float ridge_sharpness = 0.55f;     // 0 rounded, 1 knife edges
    float stream_density = 0.6f;       // 0 only the real rivers .. 1 a stream in every hollow
    float stream_wander = 0.4f;        // 0 straight down the slope .. 1 wandering
    float river_threshold_km2 = 60.f;  // drainage area at which a stream carries visible water
    float carve_depth = 18.f;          // metres cut by the largest river
    float valley_width = 700.f;        // metres, full width of the largest valley
    float wider_downstream = 0.45f;    // how much valleys widen with drainage
    float divide_mass = 0.f;           // metres piled on divides between streams
    float keep_measured = 1.f;         // 1 holds every coarse cell's average to the measured value
    float terrace_step = 0.f;          // metres between ledges; 0 disables
    float terrace_sharpness = 0.6f;
    float sea_level = 0.f;
    float lake_min_area_km2 = 1.f;
    float river_width_scale = 1.f;
    std::uint32_t seed = 1;
};

// A river that crosses the region's edge carries water from land the region doesn't contain.
struct Inflow {
    float x = 0.f; // world metres
    float z = 0.f;
    float area_km2 = 0.f;
    std::string name;
};

struct River {
    std::vector<float> x;      // world metres, upstream to downstream
    std::vector<float> z;
    std::vector<float> level;  // water surface height
    std::vector<float> width;  // metres
    std::vector<float> flow;   // drainage area in km2 at each point
    int joins = -1;            // river this one flows into; -1 for the sea, a lake or the map edge
    bool visible = false;      // carries water (else only carves a hollow)
};

enum WaterKind : std::uint8_t { WATER_NONE = 0, WATER_SEA = 1, WATER_LAKE = 2 };

struct Terrain {
    // Inputs, at the measured ("base") resolution.
    Grid<float> source;
    float spacing = 100.f;
    std::vector<Inflow> inflows;

    // Base-resolution products.
    Grid<float> prepared;            // source after lowland smoothing
    Grid<float> relief;              // local standard deviation of height, metres
    Grid<std::uint8_t> water_kind;
    Grid<float> water_level;         // water surface for sea and lakes, extended a little inland
    Grid<float> drainage_km2;        // upstream area draining through each cell
    Grid<std::int32_t> receiver;     // cell this one drains into, -1 at an outlet
    std::vector<River> rivers;       // every channel above the stream threshold

    // Fine-resolution heightfield, the one the renderer draws.
    int factor = 1;
    float fine_spacing = 100.f;
    Grid<float> height;

    float width_m() const { return static_cast<float>(source.w) * spacing; }
    float depth_m() const { return static_cast<float>(source.h) * spacing; }

    void build(const TerrainParams& p);

    // Final height at a world position (bilinear on the fine grid).
    float height_at(float x, float z) const {
        return height.bilinear(x / fine_spacing - 0.5f, z / fine_spacing - 0.5f);
    }
    // Slope in rise over run at a world position, from the fine grid.
    float slope_at(float x, float z) const;
    float base_at(const Grid<float>& g, float x, float z) const {
        return g.bilinear(x / spacing - 0.5f, z / spacing - 0.5f);
    }

    struct Timings {
        double smooth_ms = 0, water_ms = 0, routing_ms = 0, rivers_ms = 0, fine_ms = 0, carve_ms = 0;
    } timings;

private:
    void smooth_lowlands(const TerrainParams& p);
    void find_water(const TerrainParams& p);
    void route(const TerrainParams& p);
    void extract_rivers(const TerrainParams& p);
    void build_fine(const TerrainParams& p);
    void set_river_levels(const TerrainParams& p);
};

// A reproducible continent for evaluating generation without real data.
struct ProceduralParams {
    int width = 1600;
    int height = 1200;
    float spacing = 90.f;
    float land_fraction = 0.55f;
    float mountain_height = 2600.f;
    float range_count = 2.f;
    float hill_height = 260.f;
    std::uint32_t seed = 7;
};

Grid<float> generate_continent(const ProceduralParams& p);

}
