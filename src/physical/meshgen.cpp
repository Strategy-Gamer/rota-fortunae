#include "meshgen.h"

#include "core/hash.h"
#include "ecology.h"
#include "human.h"

#include <cmath>
#include <map>

namespace rota::physical {

namespace {

constexpr float PI = 3.14159265f;

struct V3 {
    float x, y, z;
    V3 operator+(const V3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    V3 operator-(const V3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    V3 operator*(float s) const { return { x * s, y * s, z * s }; }
};
V3 cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 norm(const V3& a) {
    const float l = std::sqrt(dot(a, a));
    return l > 1e-8f ? a * (1.f / l) : V3{ 0.f, 1.f, 0.f };
}

struct C4 {
    float r, g, b, a;
};
// material slots carried in vertex alpha (see the object shaders)
constexpr float SLOT_FIXED = 0.f;
constexpr float SLOT_WALL = 0.5f;
constexpr float SLOT_TINT = 1.f;
C4 rgb(int hex, float slot) { return { ((hex >> 16) & 255) / 255.f, ((hex >> 8) & 255) / 255.f, (hex & 255) / 255.f, slot }; }

struct Builder {
    MeshData m;

    void vert(const V3& p, const V3& n, const C4& c, float u, float v) {
        m.pos.insert(m.pos.end(), { p.x, p.y, p.z });
        m.nrm.insert(m.nrm.end(), { n.x, n.y, n.z });
        m.col.insert(m.col.end(), { c.r, c.g, c.b, c.a });
        m.uv.insert(m.uv.end(), { u, v });
        m.idx.push_back(static_cast<int>(m.idx.size()));
    }

    // Godot treats clockwise triangles (seen from outside) as front faces.
    void tri(V3 a, V3 b, V3 c, V3 na, V3 nb, V3 nc, const C4& col, const float* uvs = nullptr, const V3* outward = nullptr) {
        const V3 fn = cross(b - a, c - a);
        const V3 out = outward ? *outward : (na + nb + nc);
        if (dot(fn, out) > 0.f) {
            std::swap(b, c);
            std::swap(nb, nc);
            if (uvs) {
                const float sw[6] = { uvs[0], uvs[1], uvs[4], uvs[5], uvs[2], uvs[3] };
                vert(a, na, col, sw[0], sw[1]);
                vert(b, nb, col, sw[2], sw[3]);
                vert(c, nc, col, sw[4], sw[5]);
                return;
            }
        }
        vert(a, na, col, uvs ? uvs[0] : 0.f, uvs ? uvs[1] : 0.f);
        vert(b, nb, col, uvs ? uvs[2] : 0.f, uvs ? uvs[3] : 0.f);
        vert(c, nc, col, uvs ? uvs[4] : 0.f, uvs ? uvs[5] : 0.f);
    }

    void flat_tri(const V3& a, const V3& b, const V3& c, const V3& outward, const C4& col, const float* uvs = nullptr) {
        V3 n = norm(cross(b - a, c - a));
        if (dot(n, outward) < 0.f) n = n * -1.f;
        tri(a, b, c, n, n, n, col, uvs, &outward);
    }

    void quad(const V3& a, const V3& b, const V3& c, const V3& d, const V3& outward, const C4& col, bool wall_uv = false) {
        if (wall_uv) {
            // u runs along the wall's bottom edge (a->b), v up the wall
            const float len = std::sqrt(dot(b - a, b - a));
            const float u0[6] = { 0.f, a.y, len, b.y, len, c.y };
            const float u1[6] = { 0.f, a.y, len, c.y, 0.f, d.y };
            flat_tri(a, b, c, outward, col, u0);
            flat_tri(a, c, d, outward, col, u1);
        } else {
            flat_tri(a, b, c, outward, col);
            flat_tri(a, c, d, outward, col);
        }
    }

    // Axis-aligned box without a bottom; walls get window UVs when `walls` is set.
    void box(V3 lo, V3 hi, const C4& col, bool walls = false, const C4* top = nullptr) {
        const V3 p000{ lo.x, lo.y, lo.z }, p100{ hi.x, lo.y, lo.z }, p010{ lo.x, hi.y, lo.z }, p110{ hi.x, hi.y, lo.z };
        const V3 p001{ lo.x, lo.y, hi.z }, p101{ hi.x, lo.y, hi.z }, p011{ lo.x, hi.y, hi.z }, p111{ hi.x, hi.y, hi.z };
        quad(p000, p100, p110, p010, { 0, 0, -1 }, col, walls);
        quad(p101, p001, p011, p111, { 0, 0, 1 }, col, walls);
        quad(p001, p000, p010, p011, { -1, 0, 0 }, col, walls);
        quad(p100, p101, p111, p110, { 1, 0, 0 }, col, walls);
        quad(p010, p110, p111, p011, { 0, 1, 0 }, top ? *top : col);
    }

    // Gable roof over [x0,x1]x[z0,z1] from eave height y0 to ridge height y1, ridge along x.
    void gable(float x0, float x1, float z0, float z1, float y0, float y1, float overhang, const C4& roof, const C4& gable_col) {
        const float zm = 0.5f * (z0 + z1);
        const V3 a{ x0 - overhang, y0 - overhang * 0.6f, z0 - overhang }, b{ x1 + overhang, y0 - overhang * 0.6f, z0 - overhang };
        const V3 c{ x1 + overhang, y1, zm }, d{ x0 - overhang, y1, zm };
        const V3 e{ x0 - overhang, y0 - overhang * 0.6f, z1 + overhang }, f{ x1 + overhang, y0 - overhang * 0.6f, z1 + overhang };
        quad(a, b, c, d, { 0, 1, -1 }, roof);
        quad(f, e, d, c, { 0, 1, 1 }, roof);
        // gable ends
        flat_tri({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, zm }, { -1, 0, 0 }, gable_col);
        flat_tri({ x1, y0, z1 }, { x1, y0, z0 }, { x1, y1, zm }, { 1, 0, 0 }, gable_col);
    }

    // Hip roof: four sloped faces to a ridge (or point when square).
    void hip(float x0, float x1, float z0, float z1, float y0, float y1, float overhang, const C4& roof) {
        x0 -= overhang;
        x1 += overhang;
        z0 -= overhang;
        z1 += overhang;
        y0 -= overhang * 0.5f;
        const float zm = 0.5f * (z0 + z1);
        const float half = 0.5f * (z1 - z0);
        const float rx0 = std::min(x0 + half, 0.5f * (x0 + x1));
        const float rx1 = std::max(x1 - half, 0.5f * (x0 + x1));
        const V3 a{ x0, y0, z0 }, b{ x1, y0, z0 }, c{ x1, y0, z1 }, d{ x0, y0, z1 };
        const V3 r0{ rx0, y1, zm }, r1{ rx1, y1, zm };
        quad(a, b, r1, r0, { 0, 1, -1 }, roof);
        quad(c, d, r0, r1, { 0, 1, 1 }, roof);
        flat_tri(d, a, r0, { -1, 1, 0 }, roof);
        flat_tri(b, c, r1, { 1, 1, 0 }, roof);
    }

    void cylinder(V3 base, float r, float h, int sides, const C4& col, bool cap = true, float top_scale = 1.f) {
        for (int i = 0; i < sides; ++i) {
            const float a0 = 2.f * PI * static_cast<float>(i) / static_cast<float>(sides);
            const float a1 = 2.f * PI * static_cast<float>(i + 1) / static_cast<float>(sides);
            const V3 p0{ base.x + std::cos(a0) * r, base.y, base.z + std::sin(a0) * r };
            const V3 p1{ base.x + std::cos(a1) * r, base.y, base.z + std::sin(a1) * r };
            const V3 q0{ base.x + std::cos(a0) * r * top_scale, base.y + h, base.z + std::sin(a0) * r * top_scale };
            const V3 q1{ base.x + std::cos(a1) * r * top_scale, base.y + h, base.z + std::sin(a1) * r * top_scale };
            const V3 out{ std::cos(0.5f * (a0 + a1)), 0.f, std::sin(0.5f * (a0 + a1)) };
            quad(p0, p1, q1, q0, out, col);
            if (cap) flat_tri(q0, q1, { base.x, base.y + h, base.z }, { 0, 1, 0 }, col);
        }
    }

    void cone(V3 base, float r, float h, int sides, const C4& col, float smooth = 0.6f) {
        const V3 tip{ base.x, base.y + h, base.z };
        for (int i = 0; i < sides; ++i) {
            const float a0 = 2.f * PI * static_cast<float>(i) / static_cast<float>(sides);
            const float a1 = 2.f * PI * static_cast<float>(i + 1) / static_cast<float>(sides);
            const V3 p0{ base.x + std::cos(a0) * r, base.y, base.z + std::sin(a0) * r };
            const V3 p1{ base.x + std::cos(a1) * r, base.y, base.z + std::sin(a1) * r };
            const float slope = r / h;
            const V3 n0 = norm(V3{ std::cos(a0), slope, std::sin(a0) } * smooth + V3{ 0, 1, 0 } * (1.f - smooth));
            const V3 n1 = norm(V3{ std::cos(a1), slope, std::sin(a1) } * smooth + V3{ 0, 1, 0 } * (1.f - smooth));
            const V3 nt = norm(n0 + n1);
            tri(p0, p1, tip, n0, n1, nt, col);
            // underside so cones read from below the eave
            flat_tri(p1, p0, base, { 0, -1, 0 }, col);
        }
    }

    // A lumpy ellipsoid of foliage. Normals radiate from `centre` (usually the whole crown's centre)
    // mixed with the blob's own, which gives the soft, clumped shading of painted trees.
    void blob(V3 c, V3 r, int subdiv, float jitter, std::uint32_t seed, const C4& col, V3 centre, float fluff) {
        static const V3 ico[12] = { { -1, 1.618f, 0 }, { 1, 1.618f, 0 }, { -1, -1.618f, 0 }, { 1, -1.618f, 0 }, { 0, -1, 1.618f }, { 0, 1, 1.618f },
            { 0, -1, -1.618f }, { 0, 1, -1.618f }, { 1.618f, 0, -1 }, { 1.618f, 0, 1 }, { -1.618f, 0, -1 }, { -1.618f, 0, 1 } };
        static const int faces[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 }, { 11, 10, 2 },
            { 10, 7, 6 }, { 7, 1, 8 }, { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 }, { 3, 8, 9 }, { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 },
            { 8, 6, 7 }, { 9, 8, 1 } };
        std::vector<std::array<V3, 3>> tris;
        for (const auto& f : faces) tris.push_back({ norm(ico[f[0]]), norm(ico[f[1]]), norm(ico[f[2]]) });
        for (int s = 0; s < subdiv; ++s) {
            std::vector<std::array<V3, 3>> next;
            for (const auto& t : tris) {
                const V3 ab = norm(t[0] + t[1]), bc = norm(t[1] + t[2]), ca = norm(t[2] + t[0]);
                next.push_back({ t[0], ab, ca });
                next.push_back({ t[1], bc, ab });
                next.push_back({ t[2], ca, bc });
                next.push_back({ ab, bc, ca });
            }
            tris.swap(next);
        }
        auto displace = [&](const V3& d) {
            // jitter keyed by direction so shared vertices move together
            const std::uint32_t h = hash3(static_cast<int>(d.x * 1000.f), static_cast<int>(d.y * 1000.f), static_cast<int>(d.z * 1000.f), seed);
            const float k = 1.f + jitter * (unit(h) - 0.5f) * 2.f;
            return V3{ c.x + d.x * r.x * k, c.y + d.y * r.y * k, c.z + d.z * r.z * k };
        };
        for (const auto& t : tris) {
            const V3 a = displace(t[0]), b = displace(t[1]), cc = displace(t[2]);
            auto nrm = [&](const V3& p, const V3& d) { return norm(norm(p - centre) * fluff + d * (1.f - fluff)); };
            tri(a, b, cc, nrm(a, t[0]), nrm(b, t[1]), nrm(cc, t[2]), col, nullptr, nullptr);
        }
    }
};

const C4 FOLIAGE{ 1.f, 1.f, 1.f, SLOT_TINT };
const C4 TRUNK = rgb(0x5a4030, SLOT_FIXED);
const C4 DARK_TRUNK = rgb(0x3d3028, SLOT_FIXED);
const C4 WALL{ 1.f, 1.f, 1.f, SLOT_WALL };
const C4 ROOF{ 1.f, 1.f, 1.f, SLOT_TINT };
const C4 STONE = rgb(0x9c948a, SLOT_FIXED);
const C4 DARK_STONE = rgb(0x6e6a66, SLOT_FIXED);
const C4 WOOD = rgb(0x7a5a3c, SLOT_FIXED);
const C4 DARK_WOOD = rgb(0x4e3a2a, SLOT_FIXED);
const C4 BRICK = rgb(0x8e4a36, SLOT_FIXED);
const C4 IRON = rgb(0x3c3f44, SLOT_FIXED);
const C4 WHITE = rgb(0xece6da, SLOT_FIXED);

// The far variant: one crown and a three-sided trunk, for symbol levels where a tree is a few pixels.
bool far_tree(Builder& B, int species, std::uint32_t seed) {
    const auto crown = [&](V3 c, V3 r, float trunk_h, const C4& trunk) {
        if (trunk_h > 0.f) B.cylinder({ 0, 0, 0 }, 0.07f, trunk_h, 3, trunk, false);
        B.blob(c, r, 0, 0.2f, seed, FOLIAGE, c, 0.75f);
    };
    switch (species) {
    case SP_BROADLEAF: crown({ 0, 0.7f, 0 }, { 0.48f, 0.36f, 0.48f }, 0.45f, TRUNK); return true;
    case SP_FIR:
        B.cylinder({ 0, 0, 0 }, 0.06f, 0.25f, 3, DARK_TRUNK, false);
        B.cone({ 0, 0.15f, 0 }, 0.42f, 0.7f, 5, FOLIAGE, 0.7f);
        B.cone({ 0, 0.55f, 0 }, 0.28f, 0.75f, 5, FOLIAGE, 0.7f);
        return true;
    case SP_PINE: crown({ 0, 0.82f, 0 }, { 0.47f, 0.2f, 0.44f }, 0.75f, TRUNK); return true;
    case SP_OLIVE: crown({ 0, 0.5f, 0 }, { 0.42f, 0.27f, 0.38f }, 0.3f, DARK_TRUNK); return true;
    case SP_JUNGLE: crown({ 0, 0.92f, 0 }, { 0.56f, 0.36f, 0.56f }, 0.6f, TRUNK); return true;
    default: return false;
    }
}

void tree(Builder& B, int species, std::uint32_t seed, float detail) {
    if (detail < 0.f && far_tree(B, species, seed)) return;
    const int sub = detail > 0.5f ? 1 : 0;
    switch (species) {
    case SP_BROADLEAF: {
        B.cylinder({ 0, 0, 0 }, 0.06f, 0.45f, 5, TRUNK, false, 0.7f);
        const V3 centre{ 0, 0.72f, 0 };
        const int blobs = 4 + static_cast<int>(seed % 2U);
        B.blob(centre, { 0.36f, 0.3f, 0.36f }, sub, 0.25f, seed, FOLIAGE, centre, 0.75f);
        for (int i = 0; i < blobs; ++i) {
            const std::uint32_t h = rehash(seed, static_cast<std::uint32_t>(i));
            const float a = 2.f * PI * (static_cast<float>(i) + unit(h) * 0.6f) / static_cast<float>(blobs);
            const float rr = 0.22f + 0.08f * unit(rehash(h, 1));
            B.blob({ std::cos(a) * 0.24f, 0.62f + 0.18f * unit(rehash(h, 2)), std::sin(a) * 0.24f }, { rr, rr * 0.85f, rr }, sub, 0.3f, h, FOLIAGE, centre, 0.8f);
        }
        break;
    }
    case SP_FIR: {
        B.cylinder({ 0, 0, 0 }, 0.05f, 0.25f, 5, DARK_TRUNK, false);
        B.cone({ 0, 0.15f, 0 }, 0.42f, 0.62f, 7, FOLIAGE, 0.7f);
        B.cone({ 0, 0.48f, 0 }, 0.32f, 0.55f, 7, FOLIAGE, 0.7f);
        B.cone({ 0, 0.8f, 0 }, 0.2f, 0.5f, 6, FOLIAGE, 0.7f);
        break;
    }
    case SP_PINE: {
        B.cylinder({ 0, 0, 0 }, 0.05f, 0.75f, 5, TRUNK, false, 0.8f);
        const V3 centre{ 0, 0.82f, 0 };
        B.blob(centre, { 0.45f, 0.17f, 0.42f }, sub, 0.3f, seed, FOLIAGE, centre + V3{ 0, -0.3f, 0 }, 0.75f);
        B.blob({ 0.18f, 0.9f, 0.05f }, { 0.25f, 0.12f, 0.25f }, 0, 0.3f, seed + 1, FOLIAGE, centre + V3{ 0, -0.3f, 0 }, 0.75f);
        break;
    }
    case SP_CYPRESS: {
        B.cylinder({ 0, 0, 0 }, 0.04f, 0.12f, 4, DARK_TRUNK, false);
        const V3 centre{ 0, 0.85f, 0 };
        B.blob(centre, { 0.22f, 0.82f, 0.22f }, sub, 0.15f, seed, FOLIAGE, centre, 0.55f);
        break;
    }
    case SP_OLIVE: {
        B.cylinder({ 0, 0, 0 }, 0.08f, 0.3f, 5, DARK_TRUNK, false, 0.6f);
        const V3 centre{ 0, 0.48f, 0 };
        B.blob(centre, { 0.4f, 0.24f, 0.36f }, sub, 0.4f, seed, FOLIAGE, centre, 0.75f);
        B.blob({ -0.15f, 0.55f, 0.1f }, { 0.22f, 0.16f, 0.22f }, 0, 0.4f, seed + 3, FOLIAGE, centre, 0.75f);
        break;
    }
    case SP_PALM: {
        // a gently leaning trunk and drooping fronds
        for (int i = 0; i < 4; ++i) {
            const float y0 = static_cast<float>(i) * 0.28f;
            B.cylinder({ 0.02f * static_cast<float>(i * i), y0, 0 }, 0.045f, 0.29f, 5, TRUNK, false);
        }
        const V3 top{ 0.18f, 1.12f, 0 };
        for (int i = 0; i < 7; ++i) {
            const float a = 2.f * PI * static_cast<float>(i) / 7.f + 0.3f;
            const V3 dir{ std::cos(a), 0, std::sin(a) };
            const V3 side{ -dir.z, 0, dir.x };
            const V3 mid = top + dir * 0.3f + V3{ 0, 0.05f, 0 };
            const V3 tip = top + dir * 0.55f + V3{ 0, -0.22f, 0 };
            B.tri(top, mid + side * 0.09f, mid - side * 0.09f, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, FOLIAGE, nullptr, nullptr);
            B.tri(top, mid - side * 0.09f, mid + side * 0.09f, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, FOLIAGE, nullptr, nullptr);
            B.tri(mid + side * 0.09f, tip, mid - side * 0.09f, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, FOLIAGE, nullptr, nullptr);
            B.tri(mid - side * 0.09f, tip, mid + side * 0.09f, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, FOLIAGE, nullptr, nullptr);
        }
        break;
    }
    case SP_SHRUB: {
        const V3 centre{ 0, 0.18f, 0 };
        B.blob(centre, { 0.42f, 0.22f, 0.42f }, sub, 0.35f, seed, FOLIAGE, centre + V3{ 0, -0.1f, 0 }, 0.8f);
        break;
    }
    case SP_POPLAR: {
        B.cylinder({ 0, 0, 0 }, 0.05f, 0.25f, 5, TRUNK, false);
        const V3 centre{ 0, 0.85f, 0 };
        B.blob(centre, { 0.22f, 0.66f, 0.22f }, sub, 0.25f, seed, FOLIAGE, centre, 0.7f);
        break;
    }
    case SP_JUNGLE: {
        B.cylinder({ 0, 0, 0 }, 0.07f, 0.6f, 5, TRUNK, false, 0.7f);
        const V3 centre{ 0, 0.9f, 0 };
        for (int i = 0; i < 5; ++i) {
            const std::uint32_t h = rehash(seed, static_cast<std::uint32_t>(i) + 40U);
            const float a = 2.f * PI * static_cast<float>(i) / 5.f;
            B.blob({ std::cos(a) * 0.28f, 0.85f + 0.15f * unit(h), std::sin(a) * 0.28f }, { 0.3f, 0.24f, 0.3f }, sub, 0.3f, h, FOLIAGE, centre, 0.8f);
        }
        B.blob(centre + V3{ 0, 0.12f, 0 }, { 0.34f, 0.28f, 0.34f }, sub, 0.25f, seed, FOLIAGE, centre, 0.8f);
        break;
    }
    case SP_ACACIA: {
        B.cylinder({ 0, 0, 0 }, 0.05f, 0.55f, 5, TRUNK, false, 0.7f);
        const V3 centre{ 0, 0.66f, 0 };
        B.blob(centre, { 0.55f, 0.1f, 0.5f }, sub, 0.25f, seed, FOLIAGE, centre + V3{ 0, -0.4f, 0 }, 0.6f);
        break;
    }
    case SP_CACTUS: {
        B.box({ -0.07f, 0, -0.07f }, { 0.07f, 0.8f, 0.07f }, FOLIAGE);
        B.box({ 0.07f, 0.35f, -0.05f }, { 0.25f, 0.45f, 0.05f }, FOLIAGE);
        B.box({ 0.17f, 0.45f, -0.05f }, { 0.25f, 0.68f, 0.05f }, FOLIAGE);
        B.box({ -0.22f, 0.25f, -0.05f }, { -0.07f, 0.33f, 0.05f }, FOLIAGE);
        B.box({ -0.22f, 0.33f, -0.05f }, { -0.14f, 0.52f, 0.05f }, FOLIAGE);
        break;
    }
    default:
        break;
    }
}

void chimney(Builder& B, float x, float z, float y0, float h) {
    B.box({ x - 0.05f, y0, z - 0.05f }, { x + 0.05f, y0 + h, z + 0.05f }, BRICK);
}

void building(Builder& B, int kind) {
    switch (kind) {
    case B_COTTAGE:
        B.box({ -0.5f, 0, -0.42f }, { 0.5f, 0.42f, 0.42f }, WALL, true);
        B.gable(-0.5f, 0.5f, -0.42f, 0.42f, 0.42f, 0.82f, 0.06f, ROOF, WALL);
        break;
    case B_HOUSE:
        B.box({ -0.5f, 0, -0.45f }, { 0.5f, 0.72f, 0.45f }, WALL, true);
        B.gable(-0.5f, 0.5f, -0.45f, 0.45f, 0.72f, 1.12f, 0.06f, ROOF, WALL);
        chimney(B, 0.28f, 0.1f, 0.8f, 0.4f);
        break;
    case B_TOWNHOUSE:
        B.box({ -0.5f, 0, -0.48f }, { 0.5f, 1.25f, 0.48f }, WALL, true);
        B.hip(-0.5f, 0.5f, -0.48f, 0.48f, 1.25f, 1.55f, 0.05f, ROOF);
        chimney(B, -0.25f, 0.2f, 1.3f, 0.35f);
        break;
    case B_VILLA:
        B.box({ -0.5f, 0, -0.3f }, { 0.5f, 0.6f, 0.3f }, WALL, true);
        B.hip(-0.5f, 0.5f, -0.3f, 0.3f, 0.6f, 0.85f, 0.06f, ROOF);
        B.box({ 0.1f, 0, 0.3f }, { 0.5f, 0.55f, 0.5f }, WALL, true);
        B.hip(0.1f, 0.5f, 0.3f, 0.5f, 0.55f, 0.72f, 0.05f, ROOF);
        break;
    case B_BARN:
        B.box({ -0.5f, 0, -0.4f }, { 0.5f, 0.45f, 0.4f }, WOOD, true);
        B.gable(-0.5f, 0.5f, -0.4f, 0.4f, 0.45f, 0.95f, 0.07f, ROOF, WOOD);
        break;
    case B_CHURCH: {
        B.box({ -0.5f, 0, -0.28f }, { 0.25f, 0.7f, 0.28f }, WALL, true);
        B.gable(-0.5f, 0.25f, -0.28f, 0.28f, 0.7f, 1.05f, 0.04f, ROOF, WALL);
        B.box({ 0.25f, 0, -0.17f }, { 0.55f, 1.55f, 0.17f }, WALL, true);
        B.hip(0.25f, 0.55f, -0.17f, 0.17f, 1.55f, 2.1f, 0.02f, ROOF);
        // apse
        B.cylinder({ -0.5f, 0, 0 }, 0.2f, 0.55f, 6, WALL, false);
        B.cone({ -0.5f, 0.55f, 0 }, 0.22f, 0.25f, 6, ROOF, 0.3f);
        break;
    }
    case B_TOWER:
        B.cylinder({ 0, 0, 0 }, 0.45f, 1.9f, 8, STONE, true);
        for (int i = 0; i < 8; ++i) {
            const float a = 2.f * PI * static_cast<float>(i) / 8.f;
            B.box({ std::cos(a) * 0.4f - 0.07f, 1.9f, std::sin(a) * 0.4f - 0.07f }, { std::cos(a) * 0.4f + 0.07f, 2.05f, std::sin(a) * 0.4f + 0.07f }, STONE);
        }
        break;
    case B_WALL:
        B.box({ -0.5f, 0, -0.5f }, { 0.5f, 0.75f, 0.5f }, STONE);
        B.box({ -0.45f, 0.75f, -0.5f }, { -0.1f, 0.92f, 0.5f }, STONE);
        B.box({ 0.1f, 0.75f, -0.5f }, { 0.45f, 0.92f, 0.5f }, STONE);
        break;
    case B_WAREHOUSE:
        B.box({ -0.5f, 0, -0.5f }, { 0.5f, 0.32f, 0.5f }, WALL, true);
        B.gable(-0.5f, 0.5f, -0.5f, 0.5f, 0.32f, 0.5f, 0.03f, ROOF, WALL);
        break;
    case B_FACTORY: {
        B.box({ -0.5f, 0, -0.5f }, { 0.5f, 0.35f, 0.5f }, BRICK, true);
        // sawtooth roof
        for (int i = 0; i < 4; ++i) {
            const float x0 = -0.5f + 0.25f * static_cast<float>(i);
            const float x1 = x0 + 0.25f;
            B.quad({ x0, 0.35f, -0.5f }, { x1, 0.5f, -0.5f }, { x1, 0.5f, 0.5f }, { x0, 0.35f, 0.5f }, { -0.5f, 1, 0 }, ROOF);
            B.quad({ x1, 0.5f, 0.5f }, { x1, 0.5f, -0.5f }, { x1, 0.35f, -0.5f }, { x1, 0.35f, 0.5f }, { 1, 0, 0 }, rgb(0x8fa3ad, SLOT_FIXED));
        }
        B.cylinder({ 0.35f, 0, 0.3f }, 0.07f, 1.5f, 6, BRICK, true, 0.75f);
        break;
    }
    case B_APARTMENT:
        B.box({ -0.5f, 0, -0.45f }, { 0.5f, 2.1f, 0.45f }, WALL, true, &DARK_STONE);
        B.box({ -0.52f, 2.1f, -0.47f }, { 0.52f, 2.18f, 0.47f }, DARK_STONE);
        break;
    case B_WINDMILL:
        B.cylinder({ 0, 0, 0 }, 0.35f, 1.1f, 8, WHITE, false, 0.7f);
        B.cone({ 0, 1.1f, 0 }, 0.3f, 0.35f, 8, ROOF, 0.4f);
        break;
    case B_MINE: {
        // headframe, winding shed and spoil heap
        B.box({ -0.5f, 0, -0.35f }, { -0.05f, 0.35f, 0.35f }, WOOD, true);
        B.gable(-0.5f, -0.05f, -0.35f, 0.35f, 0.35f, 0.55f, 0.03f, rgb(0x5b4b40, SLOT_FIXED), WOOD);
        for (int s = -1; s <= 1; s += 2) {
            B.box({ 0.05f, 0, static_cast<float>(s) * 0.18f - 0.03f }, { 0.11f, 1.3f, static_cast<float>(s) * 0.18f + 0.03f }, DARK_WOOD);
            B.box({ 0.42f, 0, static_cast<float>(s) * 0.18f - 0.03f }, { 0.48f, 1.3f, static_cast<float>(s) * 0.18f + 0.03f }, DARK_WOOD);
        }
        B.box({ 0.05f, 1.25f, -0.24f }, { 0.48f, 1.36f, 0.24f }, DARK_WOOD);
        B.cylinder({ 0.27f, 1.36f, 0 }, 0.1f, 0.06f, 8, IRON, true);
        B.cone({ 0.6f, 0, 0.55f }, 0.5f, 0.38f, 8, rgb(0x55504a, SLOT_FIXED), 0.5f);
        break;
    }
    case B_PIER:
        B.box({ -0.5f, -0.6f, -0.5f }, { 0.5f, 0.12f, 0.5f }, WOOD);
        break;
    case B_CRANE:
        B.box({ -0.1f, 0, -0.1f }, { 0.1f, 1.8f, 0.1f }, IRON);
        B.box({ -0.3f, 1.75f, -0.08f }, { 1.2f, 1.88f, 0.08f }, IRON);
        B.box({ 1.1f, 1.0f, -0.02f }, { 1.14f, 1.75f, 0.02f }, IRON);
        break;
    case B_TEMPLE:
        B.box({ -0.5f, 0, -0.32f }, { 0.5f, 0.1f, 0.32f }, WHITE);
        for (int i = 0; i < 6; ++i) {
            const float x = -0.42f + 0.168f * static_cast<float>(i);
            B.box({ x - 0.04f, 0.1f, -0.28f }, { x + 0.04f, 0.58f, -0.2f }, WHITE);
            B.box({ x - 0.04f, 0.1f, 0.2f }, { x + 0.04f, 0.58f, 0.28f }, WHITE);
        }
        B.box({ -0.36f, 0.1f, -0.18f }, { 0.36f, 0.5f, 0.18f }, WALL, true);
        B.gable(-0.5f, 0.5f, -0.32f, 0.32f, 0.58f, 0.78f, 0.02f, ROOF, WHITE);
        break;
    case B_STATION:
        B.box({ -0.5f, 0, -0.25f }, { 0.5f, 0.45f, 0.25f }, WALL, true);
        B.hip(-0.5f, 0.5f, -0.25f, 0.25f, 0.45f, 0.65f, 0.05f, ROOF);
        break;
    case B_LIGHTHOUSE:
        B.cylinder({ 0, 0, 0 }, 0.4f, 2.4f, 8, WHITE, false, 0.65f);
        B.cylinder({ 0, 2.4f, 0 }, 0.3f, 0.3f, 8, rgb(0xffe9a0, SLOT_FIXED), false);
        B.cone({ 0, 2.7f, 0 }, 0.34f, 0.3f, 8, rgb(0xb0403a, SLOT_FIXED), 0.3f);
        break;
    default:
        B.box({ -0.5f, 0, -0.5f }, { 0.5f, 0.6f, 0.5f }, WALL, true);
        break;
    }
}

void prop(Builder& B, int a, std::uint32_t seed) {
    switch (a) {
    case A_BRIDGE_ROAD:
        // deck, parapets and arches, along x
        B.box({ -0.5f, 0.55f, -0.5f }, { 0.5f, 0.7f, 0.5f }, STONE);
        B.box({ -0.5f, 0.7f, -0.5f }, { 0.5f, 0.82f, -0.38f }, STONE);
        B.box({ -0.5f, 0.7f, 0.38f }, { 0.5f, 0.82f, 0.5f }, STONE);
        for (int i = 0; i < 3; ++i) {
            const float x = -0.33f + 0.33f * static_cast<float>(i);
            B.box({ x - 0.05f, -1.2f, -0.45f }, { x + 0.05f, 0.55f, 0.45f }, DARK_STONE);
        }
        break;
    case A_BRIDGE_RAIL:
        B.box({ -0.5f, 0.6f, -0.5f }, { 0.5f, 0.68f, 0.5f }, IRON);
        for (int i = 0; i < 6; ++i) {
            const float x0 = -0.5f + static_cast<float>(i) / 6.f;
            const float x1 = x0 + 1.f / 6.f;
            for (int s = -1; s <= 1; s += 2) {
                const float z = static_cast<float>(s) * 0.46f;
                B.box({ x0, 0.68f, z - 0.02f }, { x0 + 0.02f, 1.0f, z + 0.02f }, IRON);
                B.box({ x0, 0.98f, z - 0.02f }, { x1, 1.02f, z + 0.02f }, IRON);
            }
        }
        for (int i = 0; i < 2; ++i) B.box({ -0.27f + 0.54f * static_cast<float>(i) - 0.05f, -1.2f, -0.4f }, { -0.27f + 0.54f * static_cast<float>(i) + 0.05f, 0.6f, 0.4f }, DARK_STONE);
        break;
    case A_ROCK: {
        const V3 c{ 0, 0.15f, 0 };
        B.blob(c, { 0.5f, 0.32f, 0.45f }, 0, 0.45f, seed, { 1, 1, 1, SLOT_TINT }, c, 0.2f);
        break;
    }
    case A_SHEEP:
        B.box({ -0.5f, 0.2f, -0.3f }, { 0.5f, 0.75f, 0.3f }, WHITE);
        B.box({ 0.45f, 0.45f, -0.15f }, { 0.75f, 0.75f, 0.15f }, rgb(0x2e2a28, SLOT_FIXED));
        break;
    case A_SMOKE: {
        const V3 c{ 0, 0, 0 };
        B.blob(c, { 0.5f, 0.45f, 0.5f }, 0, 0.3f, seed, { 0.92f, 0.92f, 0.92f, SLOT_FIXED }, c, 0.9f);
        break;
    }
    case A_SHIP: {
        // hull along +x, mast and a sail tinted per instance
        const C4 hull = rgb(0x5a3e2b, SLOT_FIXED);
        B.box({ -0.45f, -0.05f, -0.16f }, { 0.35f, 0.18f, 0.16f }, hull);
        B.flat_tri({ 0.35f, -0.05f, -0.16f }, { 0.35f, 0.18f, -0.16f }, { 0.55f, 0.18f, 0 }, { 1, 0, -1 }, hull);
        B.flat_tri({ 0.35f, 0.18f, 0.16f }, { 0.35f, -0.05f, 0.16f }, { 0.55f, 0.18f, 0 }, { 1, 0, 1 }, hull);
        B.flat_tri({ 0.35f, 0.18f, -0.16f }, { 0.35f, 0.18f, 0.16f }, { 0.55f, 0.18f, 0 }, { 0, 1, 0 }, hull);
        B.box({ -0.03f, 0.18f, -0.02f }, { 0.01f, 0.9f, 0.02f }, DARK_WOOD);
        B.quad({ -0.02f, 0.3f, -0.3f }, { -0.02f, 0.3f, 0.3f }, { -0.02f, 0.85f, 0.25f }, { -0.02f, 0.85f, -0.25f }, { -1, 0, 0 }, { 1, 1, 1, SLOT_TINT });
        B.quad({ 0.0f, 0.3f, 0.3f }, { 0.0f, 0.3f, -0.3f }, { 0.0f, 0.85f, -0.25f }, { 0.0f, 0.85f, 0.25f }, { 1, 0, 0 }, { 1, 1, 1, SLOT_TINT });
        break;
    }
    case A_CART:
        B.box({ -0.5f, 0.2f, -0.3f }, { 0.3f, 0.55f, 0.3f }, WOOD);
        B.box({ -0.45f, 0.55f, -0.28f }, { 0.25f, 0.75f, 0.28f }, { 1, 1, 1, SLOT_TINT });
        B.box({ 0.35f, 0.15f, -0.12f }, { 0.75f, 0.6f, 0.12f }, rgb(0x6b4a2e, SLOT_FIXED));
        break;
    case A_TRAIN:
        B.box({ -0.5f, 0.12f, -0.3f }, { 0.5f, 0.85f, 0.3f }, { 1, 1, 1, SLOT_TINT });
        B.box({ -0.52f, 0.85f, -0.32f }, { 0.52f, 0.92f, 0.32f }, IRON);
        break;
    case A_SAILS:
        for (int i = 0; i < 4; ++i) {
            const float a = PI * 0.5f * static_cast<float>(i);
            const V3 d{ 0, std::cos(a), std::sin(a) };
            const V3 s{ 0, -std::sin(a), std::cos(a) };
            const V3 p0 = d * 0.08f + s * 0.0f, p1 = d * 0.9f, p2 = d * 0.9f + s * 0.18f, p3 = d * 0.08f + s * 0.18f;
            B.quad(p0, p1, p2, p3, { 1, 0, 0 }, WHITE);
            B.quad(p3, p2, p1, p0, { -1, 0, 0 }, WHITE);
        }
        break;
    case A_HAYSTACK:
        B.cylinder({ 0, 0, 0 }, 0.45f, 0.35f, 7, rgb(0xd8b45a, SLOT_FIXED), false);
        B.cone({ 0, 0.35f, 0 }, 0.47f, 0.4f, 7, rgb(0xd8b45a, SLOT_FIXED), 0.5f);
        break;
    default:
        break;
    }
}

} // namespace

const ArchetypeInfo& archetype_info(int a) {
    static const std::vector<ArchetypeInfo> table = [] {
        std::vector<ArchetypeInfo> t(A_COUNT);
        const char* trees[] = { "broadleaf", "fir", "pine", "cypress", "olive", "palm", "shrub", "poplar", "jungle", "acacia", "cactus" };
        const float tree_size[] = { 13.f, 10.f, 12.f, 5.f, 8.f, 9.f, 5.f, 6.f, 16.f, 12.f, 4.f };
        for (int i = 0; i < SP_COUNT; ++i) t[static_cast<std::size_t>(i)] = { trees[i], MAT_FOLIAGE, tree_size[i], true };
        const char* builds[] = { "cottage", "house", "townhouse", "villa", "barn", "church", "tower", "wall", "warehouse", "factory",
            "apartment", "windmill", "mine", "pier", "crane", "temple", "station", "lighthouse" };
        for (int i = 0; i < B_COUNT; ++i) t[static_cast<std::size_t>(A_BUILDING_FIRST + i)] = { builds[i], MAT_BUILDING, 12.f, true };
        t[A_BRIDGE_ROAD] = { "road bridge", MAT_PROP, 20.f, true };
        t[A_BRIDGE_RAIL] = { "rail bridge", MAT_PROP, 20.f, true };
        t[A_ROCK] = { "rock", MAT_PROP, 6.f, true };
        t[A_SHEEP] = { "sheep", MAT_PROP, 1.6f, false };
        t[A_SMOKE] = { "smoke", MAT_SMOKE, 6.f, false };
        t[A_SHIP] = { "ship", MAT_PROP, 30.f, true };
        t[A_CART] = { "cart", MAT_PROP, 5.f, false };
        t[A_TRAIN] = { "train car", MAT_PROP, 16.f, true };
        t[A_SAILS] = { "windmill sails", MAT_PROP, 10.f, false };
        t[A_HAYSTACK] = { "haystack", MAT_PROP, 4.f, true };
        return t;
    }();
    return table[static_cast<std::size_t>(std::clamp(a, 0, A_COUNT - 1))];
}

MeshData build_archetype_mesh(int a, std::uint32_t seed, float detail) {
    Builder B;
    if (a < A_BUILDING_FIRST) tree(B, a, seed, detail);
    else if (a < A_BUILDING_FIRST + B_COUNT) building(B, a - A_BUILDING_FIRST);
    else prop(B, a, seed);
    return std::move(B.m);
}

}
