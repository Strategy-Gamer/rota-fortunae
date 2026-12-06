#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace rota::physical {

// Every drawable thing is an archetype: one procedural mesh, drawn as GPU instances. Ids are the
// contract between the scatter (which emits instances per archetype) and the renderer (which holds
// one MultiMesh per archetype and chunk). Trees come first in Species order, then BuildingKind
// order, then the rest.
enum Archetype : int {
    A_TREE_FIRST = 0,
    A_BUILDING_FIRST = 11,
    A_BRIDGE_ROAD = 29,
    A_BRIDGE_RAIL,
    A_ROCK,
    A_SHEEP,
    A_SMOKE,
    A_SHIP,
    A_CART,
    A_TRAIN,
    A_SAILS,
    A_HAYSTACK,
    A_COUNT
};

// Which shader family draws an archetype.
enum MaterialFamily : int { MAT_FOLIAGE = 0, MAT_BUILDING = 1, MAT_SMOKE = 2, MAT_PROP = 3 };

struct MeshData {
    std::vector<float> pos;    // xyz
    std::vector<float> nrm;    // xyz
    std::vector<float> col;    // rgba: rgb part colour; a = how much the instance colour replaces it
    std::vector<float> uv;     // building walls: metres-ish along and up, for window patterns
    std::vector<int> idx;

    int vertex_count() const { return static_cast<int>(pos.size() / 3); }
};

struct ArchetypeInfo {
    std::string name;
    int family;
    float footprint;   // nominal size in metres at symbol level 0 (instances scale from it)
    bool casts_shadow;
};

const ArchetypeInfo& archetype_info(int archetype);
MeshData build_archetype_mesh(int archetype, std::uint32_t seed, float detail); // detail < 0: the far variant

}
