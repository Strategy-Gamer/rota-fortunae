#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace rota::physical {

// Every drawable thing is an archetype: one procedural mesh, drawn as GPU instances. Ids are the
// contract between the scatter (which emits instances per archetype) and the renderer (which holds
// one MultiMesh per archetype and chunk). Buildings come first in BuildingKind order, then the rest.
// Trees are not archetypes: the ground shader draws them.
enum Archetype : int {
    A_BUILDING_FIRST = 0,
    A_BRIDGE_ROAD = 18,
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
enum MaterialFamily : int { MAT_BUILDING = 0, MAT_SMOKE = 1, MAT_PROP = 2 };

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
MeshData build_archetype_mesh(int archetype, std::uint32_t seed);

}
