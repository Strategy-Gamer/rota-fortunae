#pragma once

#include <cstdint>
#include <vector>

namespace rota::physical {

// Object scatter shared by the region and planet backends. Placement hashes use world positions, so
// a chunk comes out the same whichever backend or neighbour asks for it; instances are written
// relative to an origin so planet-sized coordinates keep their precision.

constexpr int INSTANCE_FLOATS = 16;

struct Rgb {
    float r, g, b;
};
Rgb hex(int h);
Rgb jitter(Rgb c, std::uint32_t h, float amount);
// Annual mean temperature for the shaders' seasonal snow, -10..30 C in the 6-bit extra.
float temp_code(float t);
// MultiMesh layout: 3x4 row-major transform, then custom (id + hash fraction, symbol scale, colour a, colour b).
void push_instance(std::vector<float>& buf, float x, float y, float z, float yaw, float sx, float sy, float sz, int id, float hash, float scale, Rgb a,
    float extra_a, Rgb b = { 0.f, 0.f, 0.f }, float extra_b = 0.f);
int building_importance(int kind);

struct ScatterParams {
    float tree_spacing = 8.f;    // metres between crown sites; the ground shader draws the trees
    float tree_size = 1.f;
    float lone_trees = 0.035f;   // share of sites in open country that grow a tree
    float shrubs = 0.5f;
    float rocks = 0.5f;
    float building_scale = 1.f;
    float orchard_spacing = 7.f; // the ground shader's orchard rows
    float smoke = 1.f;
    float sheep = 0.6f;
};

struct GroundSample {
    float pasture = 0.f, temperature = 10.f, aridity = 1.f, rock = 0.f;
};

// What scattering asks of the ground, at world positions.
class ScatterGround {
public:
    virtual ~ScatterGround() = default;
    virtual bool inside(double x, double z) const = 0;
    virtual GroundSample sample(double x, double z) const = 0;
    virtual float height(double x, double z) const = 0;
    virtual bool water(double x, double z) const = 0;
};

struct ScatterContext {
    int level = 0;
    double x0 = 0.0, z0 = 0.0;           // chunk corner, world metres
    float size = 512.f;
    double origin_x = 0.0, origin_z = 0.0; // subtracted from every instance position
    ScatterParams p;
    float era = 1.f;
    bool mediterranean = false;
};

// Boulders and flocks; trees, orchards and hedgerows are drawn by the ground shader.
void scatter_nature(const ScatterContext& cx, const ScatterGround& g, std::vector<std::vector<float>>& out, int& count);

// One building (and its smoke), styled by climate and era. pier_level is the water a pier stands in;
// a non-zero anchor takes the symbol scale's place in the instance (planet chunks' magnified places).
void emit_building(const ScatterContext& cx, const ScatterGround& g, double x, double z, float angle, float width, float depth, int kind, std::uint32_t hash,
    float lit, float pier_level, std::vector<std::vector<float>>& out, int& count, float anchor = 0.f);

}
