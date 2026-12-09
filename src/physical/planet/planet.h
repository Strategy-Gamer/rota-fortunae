#pragma once

#include "../core/hash.h"
#include "../human.h"
#include "../ribbon.h"
#include "../scatter.h"
#include "../world_state.h"
#include "map/geography.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rota::physical::planet {

// The planet renderer's backend: the sim's whole map, drawn at any zoom from one set of pure
// functions of position. A macro layer at sim resolution (elevation, coast, drainage, climate,
// one seat per location) stays resident; everything finer is generated on demand, page by page and
// chunk by chunk, so memory follows the view, not the map. See docs/WORLD_RENDERER.md.

constexpr double PIXEL_M = 4096.0;        // render metres per sim map pixel; the world must be a whole number of level 10 pages wide
constexpr double BORDER_WANDER = 0.5 * PIXEL_M; // farther than a roughened border or a road's border crossing strays
constexpr double TEXEL0_M = 16.0;         // ground texel at page level 0
constexpr int PAGE_DATA = 64;             // data texels per page side
constexpr int PAGE_GUTTER = 2;            // texels copied from the neighbouring pages each side, so neither bilinear filtering nor the ground shader's slope taps cross a page
constexpr int PAGE_SIDE = PAGE_DATA + 2 * PAGE_GUTTER;
constexpr int PAGE_TEXELS = PAGE_SIDE * PAGE_SIDE;
constexpr int PAGE_LEVELS = 11;           // level 10 pages are 2^20 m, a whole number per world width
constexpr int MAX_SYMBOL_LEVEL = 13;   // great cities still show at 25 km/px
constexpr double DETAIL_PERIOD = 1048576.0; // procedural ground detail repeats this often (float precision)

constexpr float SWING_MAX = 32.f;          // degrees of summer warming the page's byte for it spans
constexpr float RIVER_KM2 = 2500.f;       // drainage (runoff-weighted) at which a river is drawn
constexpr float LANDFORM_SCALE = 40.f;    // landform_ units per standard deviation
constexpr int RIBBON_BANDS = 5;           // ribbon tiles come in sizes a factor of four apart

inline double texel_size(int level) { return TEXEL0_M * static_cast<double>(1 << level); }
inline double page_size(int level) { return texel_size(level) * PAGE_DATA; }
inline double chunk_size(int symbol_level) { return 1024.0 * static_cast<double>(1 << symbol_level); }
inline double ribbon_tile_size(int band) { return 4096.0 * static_cast<double>(1 << (2 * band)); }
float normal_quantile(float p); // the inverse of the standard normal distribution
// Chunks sample the page level the view shows at their zoom, so objects sit on the drawn ground.
inline int page_level_for_symbol(int k) { return std::clamp(k - 2, 0, PAGE_LEVELS - 1); }
// The coarsest symbol level a settlement of this many townspeople is drawn at, or -1, when towns of
// town_people are drawn at the closest zoom. A road is drawn while both settlements it joins are.
int last_symbol_level(float townspeople, float town_people);

enum Koppen : std::uint8_t { K_OCEAN, K_TROPICAL_WET, K_SAVANNA, K_DESERT, K_STEPPE, K_MEDITERRANEAN, K_HUMID_SUBTROPICAL, K_OCEANIC, K_CONTINENTAL, K_SUBARCTIC, K_POLAR, K_COUNT };
enum Climate : std::uint8_t { CL_NONE, CL_TROPICAL, CL_ARID, CL_TEMPERATE, CL_CONTINENTAL, CL_POLAR };
enum Vegetation : std::uint8_t { VEG_NONE, VEG_BARREN, VEG_SPARSE, VEG_GRASSLAND, VEG_LUSH, VEG_WOODS, VEG_FORESTED, VEG_JUNGLE, VEG_COUNT };
enum Topography : std::uint8_t { TOPO_NONE, TOPO_DUNES, TOPO_FLAT, TOPO_HILLS, TOPO_MOUNTAINS, TOPO_WETLANDS };

// A location as the renderer knows it: the sim's geography plus locations.csv (mock sim data).
struct LocationGeo {
    std::string name;
    float lat = 0.f, lon = 0.f;
    std::uint8_t koppen = K_OCEAN, climate = CL_NONE, vegetation = VEG_NONE, topography = TOPO_NONE;
    float relief = 0.f;
    float water_level = 0.f;   // sea locations: the surface of their water body
    bool coastal = false;
    float land_km2 = 0.f;
    float suit_mean = 0.3f;    // mean farm suitability of its land, which spreads the population's fields
    float field_shift = 0.f;   // added to its landform, so fields settled on its low ground still add up to its need
    float wood_shift = 0.f;    // and so woods settled on its high ground keep their share
    std::array<double, 4> bounds{}; // x0, z0, x1, z1 in world metres (x may run past the date line)
    double seat_x = 0.0, seat_z = 0.0;
    bool has_seat = false;
    bool port = false;
    float port_dx = 0.f, port_dz = 0.f, port_angle = 0.f; // pier root relative to the seat
};

struct Params {
    float detail = 1.f;               // relief finer than the sim map, as a share of what the map implies
    float ridge_sharpness = 0.55f;
    float coast_wander = 0.3f;        // how far coastlines stray from the sim map's, in sim pixels
    float valley_width = 900.f;
    float carve_depth = 5.f;
    float forest_cover = 1.25f;
    float rail_era = 2.8f;
    float rail_min_population = 6000.f; // both towns a railway joins
    float town_people = 1000.f;       // townspeople a seat needs to be drawn at the closest zoom
    float field_tone = 0.5f;          // how strongly fields stand out from the grass around them
    HumanParams human;                // villages, fields and towns
    ScatterParams scatter;
};

// Townspeople's share of a location's population; the rest farm.
inline float urban_share(const WorldState::Location& s) { return 0.05f + 0.15f * s.infrastructure; }

struct PageData {
    int level = 0, px = 0, pz = 0;
    std::vector<float> hw;             // height and water level, interleaved, PAGE_SIDE squared
    std::vector<std::uint8_t> a, b, c; // RGBA8: cultivated forest urban pasture | temperature aridity wetness rock | crops field-angle location-hash temperature-swing
    double ms = 0.0;
};

// A settlement as the planet places it: a location's seat, or a village on the hashed lattice.
struct Place {
    double x = 0.0, z = 0.0;
    float population = 0.f;
    std::uint32_t location = 0;
    std::uint32_t seed = 0;
    bool seat = false;
    float radius = 0.f;      // estimated built-up radius
};

struct Label {
    std::string name;
    double x = 0.0, z = 0.0;
    float y = 0.f;           // the ground or water drawn under it
    float population = 0.f;
    std::uint32_t location = 0;
    int rank = 0;            // how many symbol levels further out it is still drawn
    float lift_px = 0.f;     // its symbol's radius on screen
};

// One route as a polyline in world metres. It starts inside the map and runs on unwrapped, so a
// route across the date line leaves [0, width) rather than jumping.
struct Route {
    std::vector<double> x, z;
    int kind = 0;            // ROUTE_* as in ribbon.h
    std::array<double, 4> box{}; // x0, z0, x1, z1
};

struct Stats {
    std::atomic<std::uint64_t> pages_generated{ 0 }, page_hits{ 0 }, page_waits{ 0 }, page_ms_x1000{ 0 };
    std::atomic<std::uint64_t> ground_hits{ 0 };
    std::atomic<std::uint64_t> chunks_built{ 0 }, chunk_ms_x1000{ 0 };
    std::atomic<std::uint64_t> ribbons_built{ 0 }, ribbon_ms_x1000{ 0 };
    std::atomic<std::uint64_t> routes_refined{ 0 }, route_hits{ 0 }, route_ms_x1000{ 0 };
    std::atomic<std::uint64_t> river_polylines{ 0 };
};

class Planet {
public:
    struct LoadTimings {
        double geography = 0, height = 0, coast = 0, climate = 0, drainage = 0, places = 0, total = 0;
    };

    // Builds the macro layer. rgb is the sim's location map; height_rgb the importer's height.png
    // (16 bits in R and G). Returns false with a message when the inputs disagree.
    bool load(const std::uint8_t* rgb, int width, int height, const std::string& locations_text, const std::string& straits_text,
        const std::uint8_t* height_rgb, int height_w, int height_h, float height_offset, float height_scale, const std::string& planet_csv,
        std::string* error);
    const LoadTimings& load_timings() const { return timings_; }
    bool loaded() const { return W_ > 0; }

    double width_m() const { return static_cast<double>(W_) * PIXEL_M; }
    double depth_m() const { return static_cast<double>(H_) * PIXEL_M; }
    double equator_z() const { return equator_z_; }
    int map_width() const { return W_; }
    int map_height() const { return H_; }
    int pages_x(int level) const { return static_cast<int>(width_m() / page_size(level) + 0.5); }
    int pages_z(int level) const { return static_cast<int>(depth_m() / page_size(level) + 0.999); }
    int chunks_x(int k) const { return static_cast<int>(width_m() / chunk_size(k) + 0.999); }
    std::size_t macro_bytes() const;

    const map::Geography& geography() const { return geo_; }
    const LocationGeo& location(std::uint32_t id) const { return locs_[id]; }
    std::uint32_t location_count() const { return static_cast<std::uint32_t>(locs_.size()); }
    std::uint32_t find_location(const std::string& name) const;
    std::uint32_t location_at(double x, double z) const; // the location owning a point, borders roughened

    // Mock sim state. A change returns the world rectangles whose content it can alter; an item is
    // out of date where they come within its reach (below).
    struct StateReach {
        std::vector<std::array<double, 4>> land;   // the location's pixels and seat: ground pages, objects and roads
        std::vector<std::array<double, 4>> roads;  // neighbours whose road changed class: only roads
    };
    WorldState::Location state(std::uint32_t id) const;
    StateReach set_state(std::uint32_t id, const WorldState::Location& s);
    float era() const;
    void set_era(float era);
    Params params() const;
    void set_params(const Params& p);   // clears every derived cache; the whole view regenerates
    std::uint64_t params_version() const { return params_version_.load(std::memory_order_relaxed); }

    // Generation, safe from any thread.
    std::shared_ptr<const PageData> page(int level, int px, int pz);
    // A page already made, or else the last top-level page made under it, which the view keeps drawing
    // until it is remade: only before the top level first exists does this make one.
    std::shared_ptr<const PageData> made_page(int level, int px, int pz);
    std::vector<std::vector<float>> build_chunk(int k, int cx, int cz, int* count);
    Ribbon ribbon_tile(int what, int band, int tx, int tz);
    // The settlements whose symbols level k draws, largest first, for a view of mpp metres per pixel
    // whose ground is drawn from page_level.
    std::vector<Label> labels(double x0, double z0, double x1, double z1, int k, int page_level, double mpp, int max_count);
    std::vector<std::pair<std::string, std::string>> inspect(double x, double z);
    float height_at(double x, double z) const;  // full detail
    // The finest page level from level up whose page under (x, z) is already made: what the view
    // draws there while finer pages stream in.
    int made_level(double x, double z, int level);
    int made_level_locked(double x, double z, int level);
    // The ground as drawn at a page level (height, water surface), read from the pages already made.
    std::pair<float, float> drawn_ground(double x, double z, int level);
    // Where a ray first meets that ground, the ray's y and the ground's scaled by exag; the march
    // starts where the ray drops below top. False if it misses.
    bool ray_ground(const std::array<double, 3>& o, const std::array<double, 3>& d, float exag, int level, double step, float top,
        std::array<double, 3>& hit);
    float height_bound(double x0, double z0, double x1, double z1) const; // no ground in the rectangle rises above this
    // How far past its own rectangle each kind of item reads places, roads and location borders.
    double page_reach(int level) const;
    double chunk_reach(int k) const;
    double settlement_reach(int k) const;
    double ribbon_reach() const;
    // Drops cached pages the rectangles reach; with ground, also the physical ground they were made
    // from, which no change of state alters.
    void invalidate(const std::vector<std::array<double, 4>>& rects, bool ground);

    // Diagnostics.
    Stats& stats() { return stats_; }
    std::size_t page_cache_count() const;
    std::size_t page_cache_bytes() const;
    std::size_t ground_cache_count() const;
    std::size_t ground_cache_bytes() const;
    std::size_t route_cache_count() const;
    std::size_t river_cache_count() const;
    std::size_t page_cache_capacity = 1536;
    std::size_t ground_cache_capacity = 1024;
    std::size_t route_cache_capacity = 8192;
    std::size_t river_cache_capacity = 8192;
    std::size_t river_node_count() const { return rivers_.size(); }
    std::size_t trunk_edge_count() const { return edges_.size(); }

private:
    friend struct PageBuilder;

    // --- macro layer (immutable after load) ---
    int W_ = 0, H_ = 0;
    double equator_z_ = 0.0;
    map::Geography geo_;
    std::vector<LocationGeo> locs_;
    std::vector<float> dem_;                // metres, per pixel
    std::vector<std::int8_t> sdf_;          // signed distance to the coast in 1/16 pixel, positive on land
    std::vector<std::uint16_t> wl_index_;   // nearest water body, into water_levels_
    std::vector<float> water_levels_;
    std::vector<std::uint8_t> amp_;         // relief amplitude below the map's resolution, 8 m units
    std::vector<std::uint8_t> tsea_;        // sea-level mean temperature, (T + 30) * 4
    std::vector<std::uint8_t> moist_;       // aridity index * 100
    std::vector<std::int8_t> landform_;     // normal score of the height above the surrounding land, ranked within the location

    struct RiverNode {
        double x = 0.0, z = 0.0;            // jittered pixel centre
        float level = 0.f;                  // water surface, never rising downstream
        float width = 0.f;
        float km2 = 0.f;
        int down = -1;                      // next node, or -1 where it meets water
        int up = -1;                        // main tributary, for the curve's tangent
        int split = -1;                     // the node a distributary leaves, where its line starts
        double mouth_x = 0.0, mouth_z = 0.0;
        float mouth_level = 0.f;
        float reach = 0.f;                  // valley width, as a multiple of Params::valley_width
    };
    std::vector<RiverNode> rivers_;
    // pixel -> node, through a bitmap of river pixels ranked in pixel order
    std::vector<std::uint64_t> river_bits_;
    std::vector<std::uint32_t> river_rank_;             // river pixels before each word of river_bits_
    std::vector<int> river_of_rank_;
    std::size_t river_rank(std::size_t i) const {
        return river_rank_[i >> 6] + static_cast<std::size_t>(popcount64(river_bits_[i >> 6] & ((std::uint64_t{ 1 } << (i & 63U)) - 1)));
    }
    int river_node(std::size_t i) const { return (river_bits_[i >> 6] >> (i & 63U)) & 1U ? river_of_rank_[river_rank(i)] : -1; }

    struct TrunkEdge {
        std::uint32_t a = 0, b = 0;         // a < b
        double x = 0.0, z = 0.0;            // where the road crosses the border
        int pa = -1, pb = -1;               // border pixels on each side
    };
    std::vector<TrunkEdge> edges_;
    std::vector<std::vector<int>> loc_edges_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> seat_bins_;  // 16-pixel bins -> locations seated there
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> bound_bins_; // 16-pixel bins -> land locations whose bounds reach them
    static constexpr int BOUND_BLOCK = 16;  // pixels per side of a height-bound cell
    std::vector<float> bound_dem_, bound_amp_;  // per cell: highest map elevation, largest relief amplitude
    int bound_w_ = 0, bound_h_ = 0;
    LoadTimings timings_;

    // --- mutable state ---
    mutable std::shared_mutex state_mutex_;
    std::vector<WorldState::Location> state_;
    float era_ = 1.f;
    Params params_;
    std::atomic<std::uint64_t> params_version_{ 0 };

    // --- caches ---
    template <typename V>
    struct Lru {
        std::list<std::pair<std::uint64_t, V>> order;
        std::unordered_map<std::uint64_t, typename std::list<std::pair<std::uint64_t, V>>::iterator> index;
        const V* get(std::uint64_t key) {
            auto it = index.find(key);
            if (it == index.end()) return nullptr;
            order.splice(order.begin(), order, it->second);
            return &it->second->second;
        }
        void put(std::uint64_t key, V v, std::size_t capacity) {
            auto it = index.find(key);
            if (it != index.end()) {
                it->second->second = std::move(v);
                order.splice(order.begin(), order, it->second);
                return;
            }
            order.emplace_front(key, std::move(v));
            index[key] = order.begin();
            while (order.size() > capacity) {
                index.erase(order.back().first);
                order.pop_back();
            }
        }
        void clear() {
            order.clear();
            index.clear();
        }
    };
    mutable std::mutex page_mutex_;
    Lru<std::shared_ptr<const PageData>> pages_;
    std::uint64_t invalidations_ = 0;  // under page_mutex_; a page made across one is not cached
    std::vector<std::shared_ptr<const PageData>> top_;  // under page_mutex_: the last of each top-level page made, never evicted
    // pages being made, with the invalidation count they started under: a second request for one
    // waits for it instead of making it again (under page_mutex_)
    std::unordered_map<std::uint64_t, std::pair<std::uint64_t, std::shared_future<std::shared_ptr<const PageData>>>> making_;
    struct GroundPage {               // the ground under a page, as no change of state alters it
        std::vector<float> h, wl;     // PAGE_SIDE + 2 squared: one more ring, for slopes at the gutter
        std::vector<float> river_wet; // PAGE_SIDE squared
    };
    Lru<std::shared_ptr<const GroundPage>> grounds_;  // under page_mutex_, keyed as pages
    std::uint64_t ground_invalidations_ = 0;
    mutable std::mutex route_mutex_;
    Lru<std::shared_ptr<const Route>> routes_;
    mutable std::mutex river_mutex_;
    struct RiverLine {
        std::vector<float> dx, dz;   // offsets from the segment's start node
        std::vector<float> level, width;
        float x0 = 0.f, z0 = 0.f, x1 = 0.f, z1 = 0.f; // bounds of the offsets
    };
    mutable Lru<std::shared_ptr<const RiverLine>> river_lines_;
    mutable Stats stats_;

    // --- macro helpers (macro.cpp) ---
    std::size_t pix(int px, int py) const { return static_cast<std::size_t>(py) * W_ + static_cast<std::size_t>(px); }
    int wrap_px(int px) const { return px >= 0 && px < W_ ? px : ((px % W_) + W_) % W_; }
    double wrap_x(double x) const;
    void build_coast();
    void build_climate();
    void build_landform();
    void build_drainage(const std::vector<std::uint8_t>& lines);
    void build_places();
    void build_bounds();
    void mock_state();

    // --- pure functions of position (fine.cpp) ---
    float macro_height(double x, double z) const;
    float amplitude(double x, double z) const;
    float landform(double x, double z) const;   // landform_, in standard deviations
    float coast_distance(double x, double z, double min_wavelength, float wander) const;   // metres, positive on land
    float water_level_near(double x, double z) const;
    float terrain_detail(double x, double z, float amplitude, double min_wavelength, const Params& p) const;
    struct RiverHit {
        float dist = 1e30f, level = 0.f, width = 0.f, valley = 0.f, km2 = 0.f;
    };
    RiverHit river_near(double x, double z, double min_wavelength, const Params& p) const;
    // Height and water surface at a point, at the detail the given wavelength allows.
    void ground(double x, double z, double min_wavelength, const Params& p, float& h, float& wl, RiverHit* river) const;
    std::shared_ptr<const RiverLine> river_line(int node) const;
    std::shared_ptr<PageData> generate_page(int level, int px, int pz);
    std::shared_ptr<const GroundPage> ground_page(int level, int px, int pz, const Params& p);

    // --- places and routes (places.cpp). "Locked" helpers expect the caller to hold state_mutex_. ---
    int village_columns(const Params& p) const;
    bool village_at_locked(int gi, int gj, const Params& p, float era, Place& out) const;
    Place seat_place_locked(std::uint32_t loc, const Params& p, float era) const;
    float site_suitability(double x, double z) const;
    void villages_in(double x0, double z0, double x1, double z1, const Params& p, std::vector<Place>& out) const;
    void seats_in(double x0, double z0, double x1, double z1, std::vector<Place>& out) const;
    void locations_in(double x0, double z0, double x1, double z1, std::vector<std::uint32_t>& out) const;
    float edge_townspeople_locked(int edge) const;  // of the smaller of the two seats the edge joins
    int edge_kind_locked(int edge, float era) const;
    bool edge_rail_locked(int edge, float era, const Params& p) const;
    std::shared_ptr<const Route> trunk_half(int edge, bool from_b, int kind);
    struct RouteRef {
        std::shared_ptr<const Route> route;
        double shift = 0.0;   // add to x to bring the route next to the query
        int last_level = MAX_SYMBOL_LEVEL; // see last_symbol_level
    };
    void routes_in(double x0, double z0, double x1, double z1, std::vector<RouteRef>& out);
    double near_x(double x, double ref) const;   // x moved by whole world widths to within half a width of ref
    // How much a location's vegetation and topography classes favour fields and forest, 0..1.
    static float farm_classes(const LocationGeo& g);
    static float forest_classes(const LocationGeo& g);
    static float summer_warming(const LocationGeo& g); // warmest month above the annual mean, by Koppen class
    float farm_suitability(float slope, float temp, float ai, float rock, float classes) const;
    float wild_woods(float slope, float summer, float ai, float rock, float classes) const; // share of untilled ground under trees
    static void form_shifts(const std::vector<float>& suit, const std::vector<float>& wild, const std::vector<float>& form, LocationGeo& g);
};

}
