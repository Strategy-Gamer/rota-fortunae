#pragma once

#include "../meshgen.h"
#include "../ribbon.h"

#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>

#include <vector>

namespace godot {

// Conversions shared by the region and planet classes.
PackedFloat32Array to_packed(const std::vector<float>& v);
// Instance buffers per archetype as {"buffers": {archetype: PackedFloat32Array}, "count": n}.
Dictionary buffers_to_dict(const std::vector<std::vector<float>>& buffers, int count);
// Mesh arrays for ribbon.gdshader: UV side, UV2 (sign, width), CUSTOM0 (distance, kind, importance).
Array ribbon_to_arrays(const rota::physical::Ribbon& r);
Dictionary archetype_info_dict(int archetype);
Array archetype_mesh_arrays(int archetype, int seed, float detail);

}
