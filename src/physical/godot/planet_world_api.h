#pragma once

#include "../planet/planet.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_float64_array.hpp>

#include <memory>

namespace godot {

// The planet renderer's backend as GDScript sees it: the sim's whole map, generated page by page and
// chunk by chunk around the view. Coordinates are world metres as doubles; x wraps east-west. Every
// generation call is safe from worker threads.
class PlanetWorld : public RefCounted {
    GDCLASS(PlanetWorld, RefCounted)

public:
    PlanetWorld();

    String load(const PackedByteArray& map_rgb, int width, int height, const String& locations_text, const String& straits_text,
        const PackedByteArray& height_rgb, float height_offset, float height_scale, const String& planet_csv);
    Dictionary load_timings() const;

    // geometry
    double width_m() const;
    double depth_m() const;
    double equator_z() const;
    Vector2i map_size() const;
    double pixel_m() const;
    int page_levels() const;
    int page_texels() const;   // data texels per page side
    int page_side() const;     // with the gutter
    double page_size(int level) const;
    int pages_x(int level) const;
    int pages_z(int level) const;
    double height_at(double x, double z) const;
    double water_at(double x, double z) const;
    Vector2 drawn_ground(double x, double z, int level);  // height and water surface as drawn at a page level
    // [x, y, z] where a ray from (ox, oy, oz) first meets the drawn ground, or empty
    PackedFloat64Array ray_ground(double ox, double oy, double oz, const Vector3& dir, float exag, int level, double step, float top);
    float height_bound(double x0, double z0, double x1, double z1) const;
    void invalidate(double x0, double z0, double x1, double z1);  // drops cached pages and their ground in the rectangle
    // how far past its own rectangle an item reads a location's places, roads and borders
    double page_reach(int level) const;
    double chunk_reach(int level) const;
    double ribbon_reach() const;

    // generation
    Array page_images(int level, int px, int pz);  // [height+water RGF, A, B, C RGBA8], PAGE_SIDE square
    int max_level() const;
    double chunk_size(int level) const;
    Dictionary build_chunk(int level, int cx, int cz); // positions relative to the chunk's corner
    int ribbon_bands() const;
    double ribbon_tile_size(int band) const;
    Array ribbon_tile(int what, int band, int tx, int tz); // positions relative to the tile's corner
    Array labels(double x0, double z0, double x1, double z1, int level, int page_level, double mpp, int max_count);
    int archetype_count() const;
    Dictionary archetype_info(int archetype) const;
    Array archetype_arrays(int archetype, int seed) const;

    // the mock simulation
    int location_count() const;
    int location_at(double x, double z) const;
    int find_location(const String& name) const;
    Dictionary location_info(int location) const;
    Dictionary location_state(int location) const;
    // the world rects it dirties as {land, roads} (see Planet::StateReach), x0, z0, x1, z1 each
    Dictionary set_location_state(int location, const Dictionary& values);
    float get_era() const;
    void set_era(float era);

    // parameters (World Studio)
    Array get_params() const;
    bool set_param(const String& key, float value);
    float get_param(const String& key) const;

    // inspection and diagnostics
    Array inspect(double x, double z);
    Dictionary stats();

protected:
    static void _bind_methods();

private:
    std::unique_ptr<rota::physical::planet::Planet> planet_;
};

}
