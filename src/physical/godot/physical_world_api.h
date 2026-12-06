#pragma once

#include "../physical_world.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>

#include <memory>

namespace godot {

// The renderer's backend as GDScript sees it. It reads a WorldState (mock for now) and never touches
// the simulation; the simulation's own API stays SimWorld.
class PhysicalWorld : public RefCounted {
    GDCLASS(PhysicalWorld, RefCounted)

public:
    PhysicalWorld();

    // sources
    void load_heights_rgb8(int width, int height, float spacing, const PackedByteArray& rgb, float offset, float scale);
    void generate_procedural(const Dictionary& params);
    void add_inflow(float x, float z, float area_km2, const String& name);
    void set_places(const Array& places);

    // parameters
    Array get_params() const;
    bool set_param(const String& key, float value);
    float get_param(const String& key) const;
    void reset_params();
    int get_seed() const;
    void set_seed(int seed);

    // generation
    Dictionary generate();
    int dirty_stage() const;
    Array dirty_rects() const;
    int version(int stage) const;
    String content_hash() const;

    // geometry
    float width_m() const;
    float depth_m() const;
    Vector2i base_size() const;
    Vector2i fine_size() const;
    float spacing() const;
    float fine_spacing() const;
    float height_at(float x, float z) const;
    float water_level_at(float x, float z) const;
    Ref<Image> height_image() const;
    Ref<Image> water_image() const;
    Array ground_images() const;

    // objects
    int max_level() const;
    float chunk_size(int level) const;
    Dictionary build_chunk(int level, int cx, int cz) const;
    Dictionary traffic(double t, int level, const Rect2& area) const;
    Array ribbon_arrays(int what) const;
    Array ribbon_tiles(int what, float tile) const;
    int archetype_count() const;
    Dictionary archetype_info(int archetype) const;
    Array archetype_arrays(int archetype, int seed, float detail) const;
    PackedFloat32Array archetype_sample(int archetype) const;

    // the mock simulation
    int location_count() const;
    int location_at(float x, float z) const;
    Dictionary location_state(int location) const;
    void set_location_override(int location, const Dictionary& values);
    void clear_location_overrides();
    Array settlements() const;
    Dictionary stats() const;

    // inspection
    PackedStringArray debug_layer_names() const;
    Ref<Image> debug_layer(const String& name, int width, int height) const;
    Array inspect(float x, float z) const;

protected:
    static void _bind_methods();

private:
    std::unique_ptr<rota::physical::PhysicalWorld> world_;
};

}
