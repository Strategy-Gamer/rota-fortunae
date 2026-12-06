#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rota::physical {

// A row-major 2D field. Sample (x, y) sits at the centre of its cell, so cell coordinates map to
// world metres as (x + 0.5) * spacing, matching GPU texel centres.
template <typename T>
struct Grid {
    int w = 0;
    int h = 0;
    std::vector<T> v;

    void resize(int width, int height, T fill = T{}) {
        w = width;
        h = height;
        v.assign(static_cast<std::size_t>(width) * height, fill);
    }

    void fill(T value) { std::fill(v.begin(), v.end(), value); }

    [[nodiscard]] bool empty() const { return v.empty(); }
    [[nodiscard]] std::size_t size() const { return v.size(); }
    [[nodiscard]] bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h; }

    T& at(int x, int y) { return v[static_cast<std::size_t>(y) * w + x]; }
    const T& at(int x, int y) const { return v[static_cast<std::size_t>(y) * w + x]; }
    T& operator[](std::size_t i) { return v[i]; }
    const T& operator[](std::size_t i) const { return v[i]; }

    const T& clamped(int x, int y) const {
        return at(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1));
    }

    // Bilinear sample at cell coordinates, where (0, 0) is the centre of the first cell.
    [[nodiscard]] float bilinear(float x, float y) const {
        const float fx = std::floor(x);
        const float fy = std::floor(y);
        const int x0 = static_cast<int>(fx);
        const int y0 = static_cast<int>(fy);
        const float tx = x - fx;
        const float ty = y - fy;
        const float a = static_cast<float>(clamped(x0, y0));
        const float b = static_cast<float>(clamped(x0 + 1, y0));
        const float c = static_cast<float>(clamped(x0, y0 + 1));
        const float d = static_cast<float>(clamped(x0 + 1, y0 + 1));
        return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
    }

    // Catmull-Rom sample; keeps peaks and coastlines sharper than bilinear when upsampling.
    [[nodiscard]] float bicubic(float x, float y) const {
        const float fx = std::floor(x);
        const float fy = std::floor(y);
        const int x0 = static_cast<int>(fx);
        const int y0 = static_cast<int>(fy);
        const float tx = x - fx;
        const float ty = y - fy;
        auto cr = [](float p0, float p1, float p2, float p3, float t) {
            return p1 + 0.5f * t * (p2 - p0 + t * (2.f * p0 - 5.f * p1 + 4.f * p2 - p3 + t * (3.f * (p1 - p2) + p3 - p0)));
        };
        float rows[4];
        for (int j = 0; j < 4; ++j) {
            const int yy = y0 - 1 + j;
            rows[j] = cr(static_cast<float>(clamped(x0 - 1, yy)), static_cast<float>(clamped(x0, yy)),
                static_cast<float>(clamped(x0 + 1, yy)), static_cast<float>(clamped(x0 + 2, yy)), tx);
        }
        return cr(rows[0], rows[1], rows[2], rows[3], ty);
    }
};

// Separable box blur of radius r (in cells), repeated `passes` times (3 passes ~ Gaussian).
void box_blur(Grid<float>& g, int radius, int passes = 1);

}
