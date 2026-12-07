#include "convert.h"

#include <godot_cpp/classes/mesh.hpp>
#include <godot_cpp/core/error_macros.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/packed_vector3_array.hpp>

#include <cstring>

namespace godot {

namespace rp = rota::physical;

PackedFloat32Array to_packed(const std::vector<float>& v) {
    PackedFloat32Array a;
    a.resize(static_cast<int64_t>(v.size()));
    if (!v.empty()) std::memcpy(a.ptrw(), v.data(), v.size() * sizeof(float));
    return a;
}

Dictionary buffers_to_dict(const std::vector<std::vector<float>>& buffers, int count) {
    Dictionary out;
    Dictionary b;
    for (std::size_t a = 0; a < buffers.size(); ++a)
        if (!buffers[a].empty()) b[static_cast<int>(a)] = to_packed(buffers[a]);
    out["buffers"] = b;
    out["count"] = count;
    return out;
}

Array ribbon_to_arrays(const rp::Ribbon& r) {
    Array arrays;
    arrays.resize(Mesh::ARRAY_MAX);
    const int64_t n = static_cast<int64_t>(r.pos.size() / 3);
    if (n == 0) return Array();
    PackedVector3Array pos;
    PackedVector2Array uv, uv2;
    PackedFloat32Array custom;
    pos.resize(n);
    uv.resize(n);
    uv2.resize(n);
    custom.resize(n * 4);
    for (int64_t i = 0; i < n; ++i) {
        pos.set(i, Vector3(r.pos[i * 3], r.pos[i * 3 + 1], r.pos[i * 3 + 2]));
        uv.set(i, Vector2(r.side[i * 4], r.side[i * 4 + 1]));
        uv2.set(i, Vector2(r.side[i * 4 + 2], r.data[i * 4]));
        custom.set(i * 4, r.data[i * 4 + 1]);
        custom.set(i * 4 + 1, r.data[i * 4 + 2]);
        custom.set(i * 4 + 2, r.data[i * 4 + 3]);
        custom.set(i * 4 + 3, 0.f);
    }
    PackedInt32Array idx;
    idx.resize(static_cast<int64_t>(r.idx.size()));
    if (!r.idx.empty()) std::memcpy(idx.ptrw(), r.idx.data(), r.idx.size() * sizeof(int));
    arrays[Mesh::ARRAY_VERTEX] = pos;
    arrays[Mesh::ARRAY_TEX_UV] = uv;
    arrays[Mesh::ARRAY_TEX_UV2] = uv2;
    arrays[Mesh::ARRAY_CUSTOM0] = custom;
    arrays[Mesh::ARRAY_INDEX] = idx;
    return arrays;
}

Dictionary archetype_info_dict(int archetype) {
    ERR_FAIL_INDEX_V(archetype, rp::A_COUNT, Dictionary());
    const auto& a = rp::archetype_info(archetype);
    Dictionary d;
    d["name"] = String(a.name.c_str());
    d["family"] = a.family;
    d["footprint"] = a.footprint;
    d["casts_shadow"] = a.casts_shadow;
    return d;
}

Array archetype_mesh_arrays(int archetype, int seed, float detail) {
    ERR_FAIL_INDEX_V(archetype, rp::A_COUNT, Array());
    const rp::MeshData m = rp::build_archetype_mesh(archetype, static_cast<std::uint32_t>(seed), detail);
    const int64_t n = m.vertex_count();
    if (n == 0) return Array();
    PackedVector3Array pos, nrm;
    PackedColorArray col;
    PackedVector2Array uv;
    pos.resize(n);
    nrm.resize(n);
    col.resize(n);
    uv.resize(n);
    for (int64_t i = 0; i < n; ++i) {
        pos.set(i, Vector3(m.pos[i * 3], m.pos[i * 3 + 1], m.pos[i * 3 + 2]));
        nrm.set(i, Vector3(m.nrm[i * 3], m.nrm[i * 3 + 1], m.nrm[i * 3 + 2]));
        col.set(i, Color(m.col[i * 4], m.col[i * 4 + 1], m.col[i * 4 + 2], m.col[i * 4 + 3]));
        uv.set(i, Vector2(m.uv[i * 2], m.uv[i * 2 + 1]));
    }
    PackedInt32Array idx;
    idx.resize(static_cast<int64_t>(m.idx.size()));
    std::memcpy(idx.ptrw(), m.idx.data(), m.idx.size() * sizeof(int));
    Array arrays;
    arrays.resize(Mesh::ARRAY_MAX);
    arrays[Mesh::ARRAY_VERTEX] = pos;
    arrays[Mesh::ARRAY_NORMAL] = nrm;
    arrays[Mesh::ARRAY_COLOR] = col;
    arrays[Mesh::ARRAY_TEX_UV] = uv;
    arrays[Mesh::ARRAY_INDEX] = idx;
    return arrays;
}

}
