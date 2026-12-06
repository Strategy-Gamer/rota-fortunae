#include "physical_world_api.h"

#include <godot_cpp/classes/mesh.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/packed_vector3_array.hpp>
#include <godot_cpp/variant/rect2.hpp>

#include <cstdio>
#include <cstring>

namespace godot {

namespace rp = rota::physical;

namespace {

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

Ref<Image> grid_image(const rp::Grid<float>& g) {
    PackedByteArray bytes;
    bytes.resize(static_cast<int64_t>(g.size() * sizeof(float)));
    if (!g.empty()) std::memcpy(bytes.ptrw(), g.v.data(), g.size() * sizeof(float));
    return Image::create_from_data(g.w, g.h, false, Image::FORMAT_RF, bytes);
}

Ref<Image> rgba_image(int w, int h, const std::vector<std::uint8_t>& v) {
    PackedByteArray bytes;
    bytes.resize(static_cast<int64_t>(v.size()));
    if (!v.empty()) std::memcpy(bytes.ptrw(), v.data(), v.size());
    return Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, bytes);
}

} // namespace

PhysicalWorld::PhysicalWorld() : world_(std::make_unique<rp::PhysicalWorld>()) {}

void PhysicalWorld::load_heights_rgb8(int width, int height, float spacing, const PackedByteArray& rgb, float offset, float scale) {
    ERR_FAIL_COND_MSG(width <= 0 || height <= 0 || rgb.size() < static_cast<int64_t>(width) * height * 3, "height image does not match its size");
    std::vector<float> h(static_cast<std::size_t>(width) * height);
    const std::uint8_t* p = rgb.ptr();
    for (std::size_t i = 0; i < h.size(); ++i) h[i] = (static_cast<float>(p[i * 3]) * 256.f + static_cast<float>(p[i * 3 + 1])) / scale - offset;
    world_->load_heights(width, height, spacing, std::move(h));
}

void PhysicalWorld::generate_procedural(const Dictionary& params) {
    rp::ProceduralParams p;
    p.width = params.get("width", p.width);
    p.height = params.get("height", p.height);
    p.spacing = params.get("spacing", p.spacing);
    p.land_fraction = params.get("land_fraction", p.land_fraction);
    p.mountain_height = params.get("mountain_height", p.mountain_height);
    p.range_count = params.get("range_count", p.range_count);
    p.hill_height = params.get("hill_height", p.hill_height);
    p.seed = static_cast<std::uint32_t>(static_cast<int64_t>(params.get("seed", static_cast<int64_t>(p.seed))));
    world_->generate_procedural(p);
}

void PhysicalWorld::add_inflow(float x, float z, float area_km2, const String& name) {
    world_->add_inflow(x, z, area_km2, name.utf8().get_data());
}

void PhysicalWorld::set_places(const Array& places) {
    std::vector<rp::WorldState::Settlement> out;
    for (int64_t i = 0; i < places.size(); ++i) {
        const Dictionary d = places[i];
        rp::WorldState::Settlement s;
        s.name = String(d.get("name", "")).utf8().get_data();
        s.x = d.get("x", 0.f);
        s.z = d.get("z", 0.f);
        s.population = d.get("population", 0.f);
        s.port = d.get("port", false);
        s.fortified = d.get("fortified", false);
        s.capital = d.get("capital", false);
        out.push_back(s);
    }
    world_->set_places(std::move(out));
}

Array PhysicalWorld::get_params() const {
    Array out;
    for (const auto& d : world_->params()) {
        Dictionary e;
        e["key"] = String(d.key.c_str());
        e["studio"] = String(d.studio.c_str());
        e["label"] = String(d.label.c_str());
        e["low"] = String(d.low_text.c_str());
        e["high"] = String(d.high_text.c_str());
        e["min"] = d.min;
        e["max"] = d.max;
        e["default"] = d.def;
        e["step"] = d.step;
        e["stage"] = d.stage;
        e["value"] = *d.ptr;
        out.push_back(e);
    }
    return out;
}

bool PhysicalWorld::set_param(const String& key, float value) { return world_->set_param(key.utf8().get_data(), value); }
float PhysicalWorld::get_param(const String& key) const { return world_->get_param(key.utf8().get_data()); }
void PhysicalWorld::reset_params() { world_->reset_params(); }
int PhysicalWorld::get_seed() const { return static_cast<int>(world_->seed()); }
void PhysicalWorld::set_seed(int seed) { world_->set_seed(static_cast<std::uint32_t>(seed)); }

Dictionary PhysicalWorld::generate() {
    world_->generate();
    Dictionary out;
    Array names;
    Array ms;
    for (const auto& [name, t] : world_->timings()) {
        names.push_back(String(name.c_str()));
        ms.push_back(t);
    }
    out["stages"] = names;
    out["ms"] = ms;
    return out;
}

int PhysicalWorld::dirty_stage() const { return world_->dirty_stage(); }

Array PhysicalWorld::dirty_rects() const {
    Array out;
    for (const auto& r : world_->dirty_rects()) out.push_back(Rect2(r.x0, r.z0, r.x1 - r.x0, r.z1 - r.z0));
    return out;
}

int PhysicalWorld::version(int stage) const {
    ERR_FAIL_INDEX_V(stage, rp::STAGE_NONE + 1, 0);
    return static_cast<int>(world_->version(stage));
}

String PhysicalWorld::content_hash() const {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(world_->content_hash()));
    return String(buf);
}

float PhysicalWorld::width_m() const { return world_->terrain().width_m(); }
float PhysicalWorld::depth_m() const { return world_->terrain().depth_m(); }
Vector2i PhysicalWorld::base_size() const { return Vector2i(world_->terrain().source.w, world_->terrain().source.h); }
Vector2i PhysicalWorld::fine_size() const { return Vector2i(world_->terrain().height.w, world_->terrain().height.h); }
float PhysicalWorld::spacing() const { return world_->terrain().spacing; }
float PhysicalWorld::fine_spacing() const { return world_->terrain().fine_spacing; }

float PhysicalWorld::height_at(float x, float z) const {
    const auto& t = world_->terrain();
    if (t.height.empty()) return 0.f;
    return t.height_at(x, z);
}

float PhysicalWorld::water_level_at(float x, float z) const {
    const auto& t = world_->terrain();
    if (t.water_level.empty()) return 0.f;
    return t.base_at(t.water_level, x, z);
}

Ref<Image> PhysicalWorld::height_image() const { return grid_image(world_->terrain().height); }
Ref<Image> PhysicalWorld::water_image() const { return grid_image(world_->terrain().water_level); }

Array PhysicalWorld::ground_images() const {
    std::vector<std::uint8_t> a, b, c;
    world_->ground_layers(a, b, c);
    const int w = world_->terrain().source.w, h = world_->terrain().source.h;
    Array out;
    out.push_back(rgba_image(w, h, a));
    out.push_back(rgba_image(w, h, b));
    out.push_back(rgba_image(w, h, c));
    return out;
}

int PhysicalWorld::max_level() const { return rp::PhysicalWorld::MAX_LEVEL; }
float PhysicalWorld::chunk_size(int level) const { return world_->chunk_size(level); }

Dictionary PhysicalWorld::build_chunk(int level, int cx, int cz) const {
    int count = 0;
    const auto buffers = world_->build_chunk(level, cx, cz, &count);
    return buffers_to_dict(buffers, count);
}

Dictionary PhysicalWorld::traffic(double t, int level, const Rect2& area) const {
    int count = 0;
    const auto buffers = world_->traffic(t, level, area.position.x, area.position.y, area.get_end().x, area.get_end().y, &count);
    return buffers_to_dict(buffers, count);
}

namespace {
Array ribbon_to_arrays(const rp::PhysicalWorld::Ribbon& r) {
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
} // namespace

Array PhysicalWorld::ribbon_arrays(int what) const { return ribbon_to_arrays(world_->build_ribbon(what)); }

Array PhysicalWorld::ribbon_tiles(int what, float tile) const {
    ERR_FAIL_COND_V(tile <= 0.f, Array());
    Array out;
    for (const auto& [tx, tz, part] : rp::PhysicalWorld::tile_ribbon(world_->build_ribbon(what), tile)) {
        Array e;
        e.push_back(Vector2i(tx, tz));
        e.push_back(ribbon_to_arrays(part));
        out.push_back(e);
    }
    return out;
}

int PhysicalWorld::archetype_count() const { return rp::A_COUNT; }

Dictionary PhysicalWorld::archetype_info(int archetype) const {
    ERR_FAIL_INDEX_V(archetype, rp::A_COUNT, Dictionary());
    const auto& a = rp::archetype_info(archetype);
    Dictionary d;
    d["name"] = String(a.name.c_str());
    d["family"] = a.family;
    d["footprint"] = a.footprint;
    d["casts_shadow"] = a.casts_shadow;
    return d;
}

PackedFloat32Array PhysicalWorld::archetype_sample(int archetype) const {
    ERR_FAIL_INDEX_V(archetype, rp::A_COUNT, PackedFloat32Array());
    const std::vector<float> v = world_->sample_instance(archetype);
    PackedFloat32Array out;
    out.resize(static_cast<int64_t>(v.size()));
    std::memcpy(out.ptrw(), v.data(), v.size() * sizeof(float));
    return out;
}

Array PhysicalWorld::archetype_arrays(int archetype, int seed, float detail) const {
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

int PhysicalWorld::location_count() const { return world_->human().locations.count(); }

int PhysicalWorld::location_at(float x, float z) const {
    const auto& L = world_->human().locations;
    if (L.id.empty()) return -1;
    return L.at(x, z, world_->terrain().spacing);
}

Dictionary PhysicalWorld::location_state(int location) const {
    const auto& locs = world_->state().locations;
    ERR_FAIL_INDEX_V(location, static_cast<int>(locs.size()), Dictionary());
    const auto& L = locs[static_cast<std::size_t>(location)];
    Dictionary d;
    d["population"] = L.population;
    d["agriculture"] = L.agriculture;
    d["forestry"] = L.forestry;
    d["infrastructure"] = L.infrastructure;
    d["industry"] = L.industry;
    d["wealth"] = L.wealth;
    return d;
}

void PhysicalWorld::set_location_override(int location, const Dictionary& values) {
    ERR_FAIL_INDEX(location, location_count());
    rp::WorldState::Location L = world_->state().locations[static_cast<std::size_t>(location)];
    L.population = values.get("population", L.population);
    L.agriculture = values.get("agriculture", L.agriculture);
    L.forestry = values.get("forestry", L.forestry);
    L.infrastructure = values.get("infrastructure", L.infrastructure);
    L.industry = values.get("industry", L.industry);
    L.wealth = values.get("wealth", L.wealth);
    world_->set_location_override(location, L);
}

void PhysicalWorld::clear_location_overrides() { world_->clear_location_overrides(); }

Array PhysicalWorld::settlements() const {
    Array out;
    for (const auto& s : world_->human().settlements) {
        Dictionary d;
        d["name"] = String::utf8(s.name.c_str());
        d["x"] = s.x;
        d["z"] = s.z;
        d["population"] = s.population;
        d["built"] = s.built;
        d["named"] = s.named;
        d["capital"] = s.capital;
        d["port"] = s.port;
        d["radius"] = s.radius;
        out.push_back(d);
    }
    return out;
}

Dictionary PhysicalWorld::stats() const {
    const auto& H = world_->human();
    const auto& N = world_->network();
    Dictionary d;
    int villages = 0;
    double people = 0.0;
    for (const auto& s : H.settlements) {
        if (s.built > 0) ++villages;
        people += s.population;
    }
    double total = 0.0;
    for (const auto& l : world_->state().locations) total += l.population;
    int rail = 0, roads = 0, sea = 0;
    for (const auto& r : N.routes) {
        if (r.kind == rp::ROUTE_RAIL) ++rail;
        else if (r.kind == rp::ROUTE_SEA) ++sea;
        else ++roads;
    }
    int visible = 0;
    for (const auto& r : world_->terrain().rivers) visible += r.visible ? 1 : 0;
    d["locations"] = H.locations.count();
    d["settlements"] = villages;
    d["settled_people"] = people;
    d["population"] = total;
    d["buildings"] = static_cast<int64_t>(H.buildings.size());
    d["roads"] = roads;
    d["railways"] = rail;
    d["sea_lanes"] = sea;
    d["bridges"] = static_cast<int64_t>(N.bridges.size());
    d["mines"] = static_cast<int64_t>(N.mines.size());
    d["rivers"] = visible;
    d["layouts_reused"] = H.layouts_reused;
    return d;
}

PackedStringArray PhysicalWorld::debug_layer_names() const {
    PackedStringArray out;
    for (const auto& n : world_->debug_layer_names()) out.push_back(String(n.c_str()));
    return out;
}

Ref<Image> PhysicalWorld::debug_layer(const String& name, int width, int height) const {
    ERR_FAIL_COND_V(width <= 0 || height <= 0 || world_->terrain().height.empty(), Ref<Image>());
    const std::vector<float> rgb = world_->debug_layer(name.utf8().get_data(), width, height);
    PackedByteArray bytes;
    bytes.resize(static_cast<int64_t>(rgb.size()));
    std::uint8_t* p = bytes.ptrw();
    for (std::size_t i = 0; i < rgb.size(); ++i) p[i] = static_cast<std::uint8_t>(std::clamp(rgb[i], 0.f, 1.f) * 255.f + 0.5f);
    return Image::create_from_data(width, height, false, Image::FORMAT_RGB8, bytes);
}

Array PhysicalWorld::inspect(float x, float z) const {
    Array out;
    for (const auto& [k, v] : world_->inspect(x, z)) {
        Array row;
        row.push_back(String::utf8(k.c_str()));
        row.push_back(String::utf8(v.c_str()));
        out.push_back(row);
    }
    return out;
}

void PhysicalWorld::_bind_methods() {
    ClassDB::bind_method(D_METHOD("load_heights_rgb8", "width", "height", "spacing", "rgb", "offset", "scale"), &PhysicalWorld::load_heights_rgb8);
    ClassDB::bind_method(D_METHOD("generate_procedural", "params"), &PhysicalWorld::generate_procedural);
    ClassDB::bind_method(D_METHOD("add_inflow", "x", "z", "area_km2", "name"), &PhysicalWorld::add_inflow);
    ClassDB::bind_method(D_METHOD("set_places", "places"), &PhysicalWorld::set_places);
    ClassDB::bind_method(D_METHOD("get_params"), &PhysicalWorld::get_params);
    ClassDB::bind_method(D_METHOD("set_param", "key", "value"), &PhysicalWorld::set_param);
    ClassDB::bind_method(D_METHOD("get_param", "key"), &PhysicalWorld::get_param);
    ClassDB::bind_method(D_METHOD("reset_params"), &PhysicalWorld::reset_params);
    ClassDB::bind_method(D_METHOD("get_seed"), &PhysicalWorld::get_seed);
    ClassDB::bind_method(D_METHOD("set_seed", "seed"), &PhysicalWorld::set_seed);
    ClassDB::bind_method(D_METHOD("generate"), &PhysicalWorld::generate);
    ClassDB::bind_method(D_METHOD("dirty_stage"), &PhysicalWorld::dirty_stage);
    ClassDB::bind_method(D_METHOD("dirty_rects"), &PhysicalWorld::dirty_rects);
    ClassDB::bind_method(D_METHOD("version", "stage"), &PhysicalWorld::version);
    ClassDB::bind_method(D_METHOD("content_hash"), &PhysicalWorld::content_hash);
    ClassDB::bind_method(D_METHOD("width_m"), &PhysicalWorld::width_m);
    ClassDB::bind_method(D_METHOD("depth_m"), &PhysicalWorld::depth_m);
    ClassDB::bind_method(D_METHOD("base_size"), &PhysicalWorld::base_size);
    ClassDB::bind_method(D_METHOD("fine_size"), &PhysicalWorld::fine_size);
    ClassDB::bind_method(D_METHOD("spacing"), &PhysicalWorld::spacing);
    ClassDB::bind_method(D_METHOD("fine_spacing"), &PhysicalWorld::fine_spacing);
    ClassDB::bind_method(D_METHOD("height_at", "x", "z"), &PhysicalWorld::height_at);
    ClassDB::bind_method(D_METHOD("water_level_at", "x", "z"), &PhysicalWorld::water_level_at);
    ClassDB::bind_method(D_METHOD("height_image"), &PhysicalWorld::height_image);
    ClassDB::bind_method(D_METHOD("water_image"), &PhysicalWorld::water_image);
    ClassDB::bind_method(D_METHOD("ground_images"), &PhysicalWorld::ground_images);
    ClassDB::bind_method(D_METHOD("max_level"), &PhysicalWorld::max_level);
    ClassDB::bind_method(D_METHOD("chunk_size", "level"), &PhysicalWorld::chunk_size);
    ClassDB::bind_method(D_METHOD("build_chunk", "level", "cx", "cz"), &PhysicalWorld::build_chunk);
    ClassDB::bind_method(D_METHOD("traffic", "time", "level", "area"), &PhysicalWorld::traffic);
    ClassDB::bind_method(D_METHOD("ribbon_arrays", "what"), &PhysicalWorld::ribbon_arrays);
    ClassDB::bind_method(D_METHOD("ribbon_tiles", "what", "tile"), &PhysicalWorld::ribbon_tiles);
    ClassDB::bind_method(D_METHOD("archetype_count"), &PhysicalWorld::archetype_count);
    ClassDB::bind_method(D_METHOD("archetype_info", "archetype"), &PhysicalWorld::archetype_info);
    ClassDB::bind_method(D_METHOD("archetype_arrays", "archetype", "seed", "detail"), &PhysicalWorld::archetype_arrays);
    ClassDB::bind_method(D_METHOD("archetype_sample", "archetype"), &PhysicalWorld::archetype_sample);
    ClassDB::bind_method(D_METHOD("location_count"), &PhysicalWorld::location_count);
    ClassDB::bind_method(D_METHOD("location_at", "x", "z"), &PhysicalWorld::location_at);
    ClassDB::bind_method(D_METHOD("location_state", "location"), &PhysicalWorld::location_state);
    ClassDB::bind_method(D_METHOD("set_location_override", "location", "values"), &PhysicalWorld::set_location_override);
    ClassDB::bind_method(D_METHOD("clear_location_overrides"), &PhysicalWorld::clear_location_overrides);
    ClassDB::bind_method(D_METHOD("settlements"), &PhysicalWorld::settlements);
    ClassDB::bind_method(D_METHOD("stats"), &PhysicalWorld::stats);
    ClassDB::bind_method(D_METHOD("debug_layer_names"), &PhysicalWorld::debug_layer_names);
    ClassDB::bind_method(D_METHOD("debug_layer", "name", "width", "height"), &PhysicalWorld::debug_layer);
    ClassDB::bind_method(D_METHOD("inspect", "x", "z"), &PhysicalWorld::inspect);
}

}
