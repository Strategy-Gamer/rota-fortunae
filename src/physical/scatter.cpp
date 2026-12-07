#include "scatter.h"

#include "core/hash.h"
#include "core/noise.h"
#include "ecology.h"
#include "human.h"
#include "meshgen.h"

#include <algorithm>
#include <cmath>

namespace rota::physical {

using noise::lerp;
using noise::saturate;
using noise::smoothstep;

namespace {

constexpr float PI = 3.14159265f;
constexpr float LANE_HALF_WIDTH = 1.25f; // farm lanes between field blocks; terrain.gdshader draws them

// Two colours travel as 6-bit channels plus a 6-bit extra in one float (exact below 2^24).
float pack(Rgb c, float extra) {
    auto q = [](float v) { return static_cast<std::uint32_t>(std::lround(saturate(v) * 63.f)); };
    return static_cast<float>((q(c.r) << 18) | (q(c.g) << 12) | (q(c.b) << 6) | q(extra));
}

const int SPECIES_COLOUR[SP_COUNT] = { 0x4d7a2c, 0x2d5236, 0x3f6634, 0x2b4a2e, 0x7c8c5a, 0x5d8a38, 0x6a7a3c, 0x5c8a38, 0x3f8c2a, 0x7a8838, 0x5a8a58 };
const int BLOOM_COLOUR[3] = { 0xd9b83a, 0xc4527a, 0xd8742e }; // flowering crowns that break up a rainforest canopy
constexpr float JUNGLE_BLOOM = 0.04f;

}

Rgb hex(int h) { return { ((h >> 16) & 255) / 255.f, ((h >> 8) & 255) / 255.f, (h & 255) / 255.f }; }

Rgb jitter(Rgb c, std::uint32_t h, float amount) {
    const float k = 1.f + amount * (unit(h) - 0.5f) * 2.f;
    const float t = amount * (unit(rehash(h, 9)) - 0.5f);
    return { saturate(c.r * k + t * 0.3f), saturate(c.g * k), saturate(c.b * k - t * 0.3f) };
}

float temp_code(float t) { return saturate((t + 10.f) / 40.f); }

Rgb species_colour(int species) { return hex(SPECIES_COLOUR[species]); }

void push_instance(std::vector<float>& buf, float x, float y, float z, float yaw, float sx, float sy, float sz, int id, float hash, float scale, Rgb a,
    float extra_a, Rgb b, float extra_b) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float v[INSTANCE_FLOATS] = { c * sx, 0.f, -s * sz, x, 0.f, sy, 0.f, y, s * sx, 0.f, c * sz, z, static_cast<float>(id) + std::min(hash, 0.999f) * 0.999f, scale,
        pack(a, extra_a), pack(b, extra_b) };
    buf.insert(buf.end(), v, v + INSTANCE_FLOATS);
}

int building_importance(int kind) {
    switch (kind) {
    case B_CHURCH: case B_TEMPLE: case B_LIGHTHOUSE: return 10;
    case B_TOWER: return 9;
    case B_APARTMENT: return 8;
    case B_FACTORY: case B_TOWNHOUSE: return 7;
    case B_WALL: return 6;
    case B_VILLA: return 5;
    case B_HOUSE: return 4;
    case B_COTTAGE: case B_WAREHOUSE: return 3;
    default: return 2;
    }
}

void scatter_nature(const ScatterContext& cx, const ScatterGround& g, std::vector<std::vector<float>>& out, int& count) {
    const int level = cx.level;
    const float scale = static_cast<float>(1 << level);
    const double x0 = cx.x0, z0 = cx.z0, x1 = cx.x0 + cx.size, z1 = cx.z0 + cx.size;
    const ScatterParams& P = cx.p;
    const std::uint32_t lsalt = static_cast<std::uint32_t>(level) * 0x9e3779b9U;
    auto lx = [&](double x) { return static_cast<float>(x - cx.origin_x); };
    auto lz = [&](double z) { return static_cast<float>(z - cx.origin_z); };

    // --- trees and scrub ---
    {
        const double sp = P.tree_spacing * scale;
        const int gx0 = static_cast<int>(std::floor(x0 / sp)) - 1, gx1 = static_cast<int>(std::floor(x1 / sp)) + 1;
        const int gz0 = static_cast<int>(std::floor(z0 / sp)) - 1, gz1 = static_cast<int>(std::floor(z1 / sp)) + 1;
        for (int gj = gz0; gj <= gz1; ++gj) {
            for (int gi = gx0; gi <= gx1; ++gi) {
                const std::uint32_t h = hash2(gi, gj, SALT_TREE ^ lsalt);
                const double px = (gi + 0.1 + 0.8 * unit(h)) * sp;
                const double pz = (gj + 0.1 + 0.8 * unit(rehash(h, 1))) * sp;
                if (px < x0 || px >= x1 || pz < z0 || pz >= z1) continue;
                if (!g.inside(px, pz)) continue;
                const GroundSample S = g.sample(px, pz);
                const float F = S.forest, U = S.urban, Cu = S.cultivated;
                const float r = unit(rehash(h, 2));
                float p_tree = F + P.lone_trees * (1.f - F) * (1.f - 0.8f * Cu) * (1.f - U);
                const float garden = level <= 1 ? cx.garden_trees * U * 0.3f : 0.f;
                p_tree += garden;
                int species = -1;
                if (r < p_tree) {
                    auto w = species_weights(S.temperature, S.aridity, S.wetness, S.rock);
                    if (U > 0.15f && cx.mediterranean) {
                        w[SP_CYPRESS] += 1.2f * U;
                        w[SP_OLIVE] += 0.6f * U;
                    }
                    if (r >= F) w[SP_SHRUB] *= 0.3f; // lone trees are trees
                    float total = 0.f;
                    for (float v : w) total += v;
                    if (total > 1e-4f) {
                        float pick = unit(rehash(h, 3)) * total;
                        for (int k = 0; k < SP_COUNT; ++k) {
                            pick -= w[static_cast<std::size_t>(k)];
                            if (pick <= 0.f) {
                                species = k;
                                break;
                            }
                        }
                        if (species < 0) species = SP_COUNT - 1;
                    }
                } else if (level <= 2 && P.shrubs > 0.f) {
                    const float shrub = P.shrubs * 0.35f * smoothstep(0.15f, 0.5f, S.aridity) * smoothstep(4.f, 12.f, S.temperature) * (1.f - Cu) * (1.f - U) * (1.f - 0.5f * F);
                    if (r < p_tree + shrub) species = SP_SHRUB;
                }
                if (species < 0) continue;
                if (g.water(px, pz)) continue;
                const float size = archetype_info(species).footprint * P.tree_size * (0.7f + 0.6f * unit(rehash(h, 4))) * scale;
                if (level == 0 && g.occupied(px, pz, size * 0.3f)) continue;
                const float sy = size * (0.85f + 0.35f * unit(rehash(h, 5)));
                Rgb col = jitter(species_colour(species), rehash(h, 6), species == SP_JUNGLE ? 0.3f : 0.16f);
                if (species == SP_JUNGLE && unit(rehash(h, 10)) < JUNGLE_BLOOM) col = hex(BLOOM_COLOUR[rehash(h, 11) % 3U]);
                // drier and higher ground greys the foliage a little
                const float dry = 1.f - smoothstep(0.3f, 1.f, S.aridity);
                col = { lerp(col.r, col.r * 1.08f + 0.04f, dry), lerp(col.g, col.g * 1.02f, dry), lerp(col.b, col.b * 0.9f, dry) };
                push_instance(out[static_cast<std::size_t>(A_TREE_FIRST + species)], lx(px), g.height(px, pz), lz(pz), unit(rehash(h, 7)) * 2.f * PI, size, sy, size,
                    species, unit(rehash(h, 9)), scale, col, temp_code(S.temperature));
                ++count;
            }
        }
    }

    // --- orchards, olive groves and hedgerows, aligned with the parcels the terrain shader draws ---
    if (level <= 2) {
        const float fscale = static_cast<float>(1 << std::max(0, level - 1));
        const float block = 380.f * cx.field_size * fscale;
        const float strip = 34.f * cx.field_size * fscale;
        const float sp = P.orchard_spacing * scale;
        // parcels live in detail coordinates; to_world takes a point there back to the world
        const float dx0 = static_cast<float>(cx.detail_x0), dz0 = static_cast<float>(cx.detail_z0);
        const float dx1 = dx0 + cx.size, dz1 = dz0 + cx.size;
        const double wx = cx.x0 - cx.detail_x0, wz = cx.z0 - cx.detail_z0;
        auto angle_at = [&](float x, float z) { return g.field_angle(x + wx, z + wz); };
        const int bx0 = static_cast<int>(std::floor(dx0 / block)) - 1, bx1 = static_cast<int>(std::floor(dx1 / block)) + 1;
        const int bz0 = static_cast<int>(std::floor(dz0 / block)) - 1, bz1 = static_cast<int>(std::floor(dz1 / block)) + 1;
        for (int bj = bz0; bj <= bz1; ++bj) {
            for (int bi = bx0; bi <= bx1; ++bi) {
                const std::uint32_t bh = hash2(bi, bj, SALT_PARCEL);
                const float sx = (static_cast<float>(bi) + 0.15f + 0.7f * unit(bh)) * block;
                const float sz = (static_cast<float>(bj) + 0.15f + 0.7f * unit(rehash(bh, 1))) * block;
                const float ang = static_cast<float>(angle_at(sx, sz)) * (PI / 256.f) + (unit(rehash(bh, 2)) - 0.5f) * 0.25f;
                const float ca = std::cos(ang), sa = std::sin(ang);
                const int n = static_cast<int>(block * 1.6f / sp);
                for (int vj = -n; vj <= n; ++vj) {
                    for (int ui = -n; ui <= n; ++ui) {
                        const float u = static_cast<float>(ui) * sp, v = static_cast<float>(vj) * sp;
                        const float qx = sx + u * ca - v * sa;
                        const float qz = sz + u * sa + v * ca;
                        if (qx < dx0 || qx >= dx1 || qz < dz0 || qz >= dz1) continue;
                        const double px = qx + wx, pz = qz + wz;
                        if (!g.inside(px, pz)) continue;
                        const ParcelInfo Pc = parcel_at(qx, qz, block, strip, angle_at);
                        if (Pc.block_hash != bh || Pc.block_edge < LANE_HALF_WIDTH * fscale + sp * 0.5f) continue;
                        if (unit(Pc.parcel_hash) >= g.cultivated(Pc.cx + wx, Pc.cz + wz)) continue;
                        const std::uint8_t cb = g.crop(Pc.cx + wx, Pc.cz + wz);
                        const int cropk = unit(rehash(Pc.parcel_hash, 5)) < 0.62f ? (cb & 15) : (cb >> 4);
                        const std::uint32_t th = hash2(static_cast<std::int32_t>(qx * 8.f), static_cast<std::int32_t>(qz * 8.f), SALT_FIELD_ORCHARD);
                        const bool edge = std::fabs(Pc.v) > Pc.width * 0.5f - sp * 0.6f || std::fabs(Pc.u) > Pc.length * 0.5f - sp * 0.6f;
                        int species = -1;
                        float sz_mul = 1.f;
                        float T = 0.f;
                        bool have_t = false;
                        if (!edge && (cropk == CROP_OLIVE || cropk == CROP_ORCHARD)) {
                            species = cropk == CROP_OLIVE ? SP_OLIVE : SP_BROADLEAF;
                            sz_mul = cropk == CROP_OLIVE ? 0.8f : 0.5f;
                        } else if (level <= 1 && edge && std::fabs(Pc.v) > Pc.width * 0.5f - sp * 0.6f) {
                            // a hedge runs the whole length of a field's side, or not at all
                            const std::uint32_t eh = rehash(Pc.parcel_hash, Pc.v > 0.f ? 11U : 12U);
                            if (unit(eh) < cx.hedgerows * 0.3f && unit(th) < 0.85f) {
                                T = g.sample(px, pz).temperature;
                                have_t = true;
                                const float pick = unit(rehash(eh, 1));
                                species = (cx.mediterranean && T > 12.f) ? (pick < 0.2f ? SP_CYPRESS : (pick < 0.7f ? SP_BROADLEAF : SP_OLIVE))
                                                                         : (pick < 0.7f ? SP_BROADLEAF : SP_POPLAR);
                                sz_mul = 0.75f;
                            }
                        }
                        if (species < 0) continue;
                        if (g.water(px, pz)) continue;
                        if (level == 0 && g.occupied(px, pz, 2.f)) continue;
                        if (!have_t) T = g.sample(px, pz).temperature;
                        const float size = archetype_info(species).footprint * sz_mul * P.tree_size * (0.85f + 0.3f * unit(rehash(th, 2))) * scale;
                        Rgb col = jitter(cropk == CROP_ORCHARD && species == SP_BROADLEAF ? hex(0x6c9a3a) : species_colour(species), rehash(th, 3), 0.1f);
                        push_instance(out[static_cast<std::size_t>(A_TREE_FIRST + species)], lx(px), g.height(px, pz), lz(pz), unit(rehash(th, 4)) * 6.28f, size,
                            size * (0.9f + 0.2f * unit(rehash(th, 5))), size, species, unit(rehash(th, 7)), scale, col, temp_code(T));
                        ++count;
                    }
                }
            }
        }
    }

    // --- boulders on rocky ground ---
    if (level <= 4 && P.rocks > 0.f) {
        const double sp = 26.0 * scale;
        for (int gj = static_cast<int>(std::floor(z0 / sp)); gj <= static_cast<int>(std::floor(z1 / sp)); ++gj) {
            for (int gi = static_cast<int>(std::floor(x0 / sp)); gi <= static_cast<int>(std::floor(x1 / sp)); ++gi) {
                const std::uint32_t h = hash2(gi, gj, SALT_ROCK ^ lsalt);
                const double px = (gi + unit(h)) * sp, pz = (gj + unit(rehash(h, 1))) * sp;
                if (px < x0 || px >= x1 || pz < z0 || pz >= z1 || !g.inside(px, pz)) continue;
                const float rock = g.sample(px, pz).rock;
                if (unit(rehash(h, 2)) >= rock * rock * P.rocks * 0.7f) continue;
                if (g.water(px, pz)) continue;
                const float size = (3.f + 6.f * unit(rehash(h, 3))) * scale;
                const float gr = 0.5f + 0.15f * unit(rehash(h, 4));
                push_instance(out[A_ROCK], lx(px), g.height(px, pz) - size * 0.1f, lz(pz), unit(rehash(h, 5)) * 6.28f, size, size * (0.6f + 0.5f * unit(rehash(h, 6))), size,
                    0, unit(rehash(h, 7)), scale, { gr * 1.02f, gr, gr * 0.95f }, 0.f);
                ++count;
            }
        }
    }

    // --- flocks on pasture ---
    if (level == 0 && P.sheep > 0.f) {
        const double sp = 220.0;
        for (int gj = static_cast<int>(std::floor(z0 / sp)); gj <= static_cast<int>(std::floor(z1 / sp)); ++gj) {
            for (int gi = static_cast<int>(std::floor(x0 / sp)); gi <= static_cast<int>(std::floor(x1 / sp)); ++gi) {
                const std::uint32_t h = hash2(gi, gj, 0x5eebu);
                const double fx = (gi + unit(h)) * sp, fz = (gj + unit(rehash(h, 1))) * sp;
                if (fx < x0 || fx >= x1 || fz < z0 || fz >= z1 || !g.inside(fx, fz)) continue;
                if (unit(rehash(h, 2)) >= g.sample(fx, fz).pasture * P.sheep * 0.6f) continue;
                const int n = 5 + static_cast<int>(rehash(h, 3) % 9U);
                for (int q = 0; q < n; ++q) {
                    const std::uint32_t qh = rehash(h, 10U + static_cast<std::uint32_t>(q));
                    const float a = unit(qh) * 6.28f, d = 12.f * std::sqrt(unit(rehash(qh, 1)));
                    const double px = fx + std::cos(a) * d, pz = fz + std::sin(a) * d;
                    if (g.water(px, pz)) continue;
                    push_instance(out[A_SHEEP], lx(px), g.height(px, pz), lz(pz), unit(rehash(qh, 2)) * 6.28f, 1.6f, 1.4f, 1.6f, 0, unit(qh), 1.f, { 0.93f, 0.91f, 0.86f },
                        0.f);
                    ++count;
                }
            }
        }
    }
}

void emit_building(const ScatterContext& cx, const ScatterGround& g, double x, double z, float angle, float width, float depth, int kind, std::uint32_t hash,
    float lit, float pier_level, std::vector<std::vector<float>>& out, int& count) {
    const float scale = static_cast<float>(1 << cx.level);
    const float bscale = cx.p.building_scale;
    const float sw = width * bscale * scale, sd = depth * bscale * scale;
    const float sy = (kind == B_WALL ? 6.f : (kind == B_PIER ? 3.f : std::min(width, 14.f))) * bscale * scale;
    const float c = std::cos(angle), sn = std::sin(angle);
    float y = g.height(x, z);
    if (kind == B_PIER) {
        y = pier_level;
    } else {
        // sit on the lowest corner so slopes don't leave buildings floating
        for (int k = 0; k < 4; ++k) {
            const float ux = ((k & 1) ? 0.5f : -0.5f) * sw, uz = ((k & 2) ? 0.5f : -0.5f) * sd;
            y = std::min(y, g.height(x + ux * c - uz * sn, z + ux * sn + uz * c));
        }
    }
    const GroundSample S = g.sample(x, z);
    const float T = S.temperature, AI = S.aridity;
    Rgb roof, wall;
    const std::uint32_t h = hash;
    if (cx.era >= 3.2f && unit(rehash(h, 20)) < 0.35f) {
        roof = jitter(hex(0x5e6168), rehash(h, 21), 0.12f);
    } else if (T > 19.f && AI > 0.9f) {
        roof = jitter(hex(unit(rehash(h, 22)) < 0.5f ? 0xb39a5c : 0x8a8f94), rehash(h, 21), 0.15f);
    } else if (AI < 0.3f) {
        roof = jitter(hex(0xc2a079), rehash(h, 21), 0.1f);
    } else if (T > 11.5f || cx.mediterranean) {
        const int pal[5] = { 0xb5553c, 0xc46a43, 0xa8493a, 0xcf7a4c, 0x9c5a48 };
        roof = jitter(hex(pal[rehash(h, 23) % 5U]), rehash(h, 21), 0.12f);
    } else if (T > 5.f) {
        const int pal[4] = { 0x7a3b2e, 0x5c4a42, 0x6b6b70, 0x8a4a34 };
        roof = jitter(hex(pal[rehash(h, 23) % 4U]), rehash(h, 21), 0.12f);
    } else {
        const int pal[3] = { 0x4a4a50, 0x3e4a44, 0x5a3a32 };
        roof = jitter(hex(pal[rehash(h, 23) % 3U]), rehash(h, 21), 0.12f);
    }
    if (kind == B_CHURCH && T > 11.5f) roof = jitter(hex(0x8a4a3a), rehash(h, 24), 0.1f);
    if (AI < 0.3f) {
        wall = jitter(hex(0xcfae82), rehash(h, 25), 0.08f);
    } else if (T > 11.5f || cx.mediterranean) {
        const int pal[4] = { 0xf0e8d6, 0xe8d8b2, 0xf3efe6, 0xdcc9a2 };
        wall = jitter(hex(pal[rehash(h, 26) % 4U]), rehash(h, 25), 0.05f);
    } else {
        const int pal[4] = { 0xd9ccb2, 0xc9a27e, 0xe2dccd, 0xb07a5c };
        wall = jitter(hex(pal[rehash(h, 26) % 4U]), rehash(h, 25), 0.05f);
    }
    const float bx = static_cast<float>(x - cx.origin_x), bz = static_cast<float>(z - cx.origin_z);
    push_instance(out[static_cast<std::size_t>(A_BUILDING_FIRST + kind)], bx, y, bz, angle, sw, sy, sd, kind, unit(rehash(h, 27)), scale, roof, lit, wall, temp_code(T));
    ++count;
    // smoke: factories always, houses in the cold months (the shader hides it otherwise)
    if (cx.level <= 2 && cx.p.smoke > 0.f) {
        const bool factory = kind == B_FACTORY;
        const bool house = (kind == B_HOUSE || kind == B_TOWNHOUSE || kind == B_COTTAGE) && unit(rehash(h, 30)) < 0.22f * cx.p.smoke;
        if (factory || house) {
            const float ox = factory ? 0.35f * sw : 0.28f * sw, oz = factory ? 0.3f * sd : 0.1f * sd;
            const float top = factory ? 1.5f * sy : 1.2f * sy;
            const int puffs = factory ? 6 : 3;
            const float puff = (factory ? 9.f : 4.f) * scale * cx.p.smoke;
            for (int q = 0; q < puffs; ++q) {
                push_instance(out[A_SMOKE], bx + ox * c - oz * sn, y + top, bz + ox * sn + oz * c, 0.f, puff, (factory ? 8.f : 3.5f) * scale, puff, factory ? 1 : 0,
                    unit(rehash(h, 31)), scale, factory ? Rgb{ 0.55f, 0.55f, 0.56f } : Rgb{ 0.85f, 0.85f, 0.86f }, static_cast<float>(q) / static_cast<float>(puffs));
                ++count;
            }
        }
    }
}

}
