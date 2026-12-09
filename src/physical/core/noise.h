#pragma once

#include "hash.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rota::physical::noise {

// std::floor without the C runtime call MSVC makes for it, which dominated the planet's sampling.
inline float fast_floor(float x) {
    const float t = static_cast<float>(static_cast<std::int32_t>(x));
    return t > x ? t - 1.f : t;
}
inline double fast_floor(double x) {
    const double t = static_cast<double>(static_cast<std::int64_t>(x));
    return t > x ? t - 1.0 : t;
}

// Gradient noise of one lattice cell: corners (ix, iy) and (ix1, iy1), offset (dx, dy) inside it.
// Callers that own the lattice (wrapping, double-precision coordinates) start here.
inline float gradient_cell(int ix, int iy, int ix1, int iy1, float dx, float dy, std::uint32_t seed) {
    static constexpr float GX[16] = { 1.f, 0.9239f, 0.7071f, 0.3827f, 0.f, -0.3827f, -0.7071f, -0.9239f,
        -1.f, -0.9239f, -0.7071f, -0.3827f, 0.f, 0.3827f, 0.7071f, 0.9239f };
    static constexpr float GY[16] = { 0.f, 0.3827f, 0.7071f, 0.9239f, 1.f, 0.9239f, 0.7071f, 0.3827f,
        0.f, -0.3827f, -0.7071f, -0.9239f, -1.f, -0.9239f, -0.7071f, -0.3827f };
    auto g = [&](int cx, int cy, float ox, float oy) {
        const std::uint32_t k = hash2(cx, cy, seed) & 15U;
        return GX[k] * ox + GY[k] * oy;
    };
    const float n00 = g(ix, iy, dx, dy);
    const float n10 = g(ix1, iy, dx - 1.f, dy);
    const float n01 = g(ix, iy1, dx, dy - 1.f);
    const float n11 = g(ix1, iy1, dx - 1.f, dy - 1.f);
    const float u = dx * dx * dx * (dx * (dx * 6.f - 15.f) + 10.f);
    const float v = dy * dy * dy * (dy * (dy * 6.f - 15.f) + 10.f);
    const float a = n00 + (n10 - n00) * u;
    const float b = n01 + (n11 - n01) * u;
    return 1.414f * (a + (b - a) * v);
}

// Gradient noise in about [-1, 1]; 16 fixed unit gradients keep it cheap and portable.
inline float gradient(float x, float y, std::uint32_t seed) {
    const float fx = fast_floor(x);
    const float fy = fast_floor(y);
    const int ix = static_cast<int>(fx);
    const int iy = static_cast<int>(fy);
    return gradient_cell(ix, iy, ix + 1, iy + 1, x - fx, y - fy, seed);
}

inline float fbm(float x, float y, int octaves, std::uint32_t seed, float lacunarity = 2.f, float gain = 0.5f) {
    float sum = 0.f;
    float amp = 1.f;
    float norm = 0.f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * gradient(x, y, seed + static_cast<std::uint32_t>(i) * 131U);
        norm += amp;
        amp *= gain;
        // rotate each octave so the lattice never lines up
        const float nx = (x * 0.8f - y * 0.6f) * lacunarity;
        y = (x * 0.6f + y * 0.8f) * lacunarity;
        x = nx;
    }
    return sum / norm;
}

// Ridged multifractal in [0, 1]: sharp crests where the noise crosses zero; each octave is weighted
// by the one before so detail gathers along the crests. `sharpness` 0 is rounded, 1 knife-edged.
inline float ridged(float x, float y, int octaves, std::uint32_t seed, float sharpness) {
    float sum = 0.f;
    float amp = 0.5f;
    float weight = 1.f;
    float norm = 0.f;
    const float power = 1.f + 2.f * sharpness;
    for (int i = 0; i < octaves; ++i) {
        float n = 1.f - std::fabs(gradient(x, y, seed + static_cast<std::uint32_t>(i) * 977U));
        n = std::pow(std::max(n, 0.f), power);
        sum += n * amp * weight;
        norm += amp;
        weight = std::min(1.f, std::max(0.f, n * 1.5f));
        amp *= 0.5f;
        const float nx = (x * 0.8f - y * 0.6f) * 2.03f;
        y = (x * 0.6f + y * 0.8f) * 2.03f;
        x = nx;
    }
    return sum / norm;
}

inline float smoothstep(float e0, float e1, float x) {
    const float t = std::min(1.f, std::max(0.f, (x - e0) / (e1 - e0)));
    return t * t * (3.f - 2.f * t);
}

inline float saturate(float x) { return std::min(1.f, std::max(0.f, x)); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

}
