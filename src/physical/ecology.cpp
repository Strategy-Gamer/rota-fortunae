#include "ecology.h"

#include "core/noise.h"
#include "core/parallel.h"

#include <chrono>
#include <cmath>

namespace rota::physical {

using noise::lerp;
using noise::saturate;
using noise::smoothstep;

namespace {

float bell(float x, float centre, float half_width) {
    const float d = (x - centre) / half_width;
    return std::exp(-d * d);
}

} // namespace

std::array<float, SP_COUNT> species_weights(float t, float ai, float wet, float rock) {
    std::array<float, SP_COUNT> w{};
    const float warm = smoothstep(12.f, 16.f, t);
    const float dry = 1.f - smoothstep(0.55f, 1.1f, ai);
    w[SP_BROADLEAF] = bell(t, 10.f, 6.f) * smoothstep(0.45f, 0.9f, ai) * (1.f - 0.5f * warm * dry);
    w[SP_FIR] = bell(t, 4.5f, 4.f) * smoothstep(0.7f, 1.2f, ai);
    w[SP_PINE] = (bell(t, 6.f, 6.f) * 0.8f + 0.7f * warm * smoothstep(0.25f, 0.5f, ai)) * (0.6f + 0.8f * rock);
    w[SP_CYPRESS] = 0.12f * warm * dry;
    w[SP_OLIVE] = 0.0f; // olives are planted, not wild; the scatter adds them to groves
    w[SP_PALM] = smoothstep(19.f, 23.f, t) * (0.3f + 0.7f * wet);
    w[SP_SHRUB] = 0.35f * smoothstep(8.f, 14.f, t) * bell(ai, 0.55f, 0.35f) + 0.1f * smoothstep(0.f, 1.f, rock);
    w[SP_POPLAR] = 0.9f * wet * smoothstep(3.f, 8.f, t) + 0.6f * bell(t, 1.f, 3.f) * smoothstep(0.4f, 0.8f, ai);
    w[SP_JUNGLE] = smoothstep(20.f, 24.f, t) * smoothstep(1.1f, 1.6f, ai) * 2.f;
    w[SP_ACACIA] = smoothstep(18.f, 22.f, t) * bell(ai, 0.35f, 0.2f);
    w[SP_CACTUS] = smoothstep(14.f, 20.f, t) * (1.f - smoothstep(0.12f, 0.3f, ai)) * 0.6f;
    return w;
}

void Ecology::build(const Terrain& terrain, const ClimateParams& p, std::uint32_t seed) {
    const auto t0 = std::chrono::steady_clock::now();
    const Grid<float>& h = terrain.prepared;
    const int w = h.w;
    const int hh = h.h;
    const float s = terrain.spacing;

    // slope and the windward component of the gradient at base resolution
    slope.resize(w, hh);
    Grid<float> windward;
    windward.resize(w, hh);
    const float wa = p.wind_from * 3.14159265f / 180.f;
    const float wind_x = -std::sin(wa); // the wind blows towards this direction
    const float wind_z = std::cos(wa);
    parallel_rows(hh, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float gx = (h.clamped(x + 1, y) - h.clamped(x - 1, y)) / (2.f * s);
            const float gz = (h.clamped(x, y + 1) - h.clamped(x, y - 1)) / (2.f * s);
            slope.at(x, y) = std::sqrt(gx * gx + gz * gz);
            windward.at(x, y) = gx * wind_x + gz * wind_z; // rising along the wind: windward
        }
    });
    Grid<float> lift = windward;
    box_blur(lift, std::max(1, static_cast<int>(2500.f / s)), 2);
    Grid<float> smooth_h = h;
    box_blur(smooth_h, std::max(1, static_cast<int>(3000.f / s)), 2);

    // wetness: drainage area marks where water gathers; blurred so banks and valley floors share it
    wetness.resize(w, hh);
    for (std::size_t i = 0; i < wetness.size(); ++i) {
        const float d = terrain.drainage_km2[i];
        float v = smoothstep(0.f, 3.f, std::log10(d + 0.01f) + 1.f) * 0.35f + smoothstep(1.f, 3.f, std::log10(d + 0.01f)) * 0.65f;
        if (terrain.water_kind[i] == WATER_LAKE) v = 1.f;
        wetness[i] = v;
    }
    box_blur(wetness, std::max(1, static_cast<int>(350.f / s)), 2);
    for (std::size_t i = 0; i < wetness.size(); ++i) wetness[i] = saturate(wetness[i] * 1.6f * p.riparian);

    temperature.resize(w, hh);
    precipitation.resize(w, hh);
    aridity.resize(w, hh);
    rock.resize(w, hh);
    forest_potential.resize(w, hh);
    parallel_rows(hh, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            const float elev = std::max(0.f, h[i]);
            const float wx = (static_cast<float>(x) + 0.5f) * s;
            const float wz = (static_cast<float>(y) + 0.5f) * s;
            const float t = p.sea_level_temperature - p.lapse_rate * elev * 0.001f;
            float pr = p.precipitation + p.orographic * std::max(0.f, smooth_h[i]);
            pr *= 1.f + p.rain_shadow * std::clamp(lift[i] * 12.f, -0.8f, 1.2f);
            pr *= 0.9f + 0.2f * noise::fbm(wx / 30000.f, wz / 30000.f, 2, seed + 91);
            const float pet = 280.f + 62.f * std::max(t, 0.f) * (0.75f + 0.5f * p.summer_drought);
            const float ai = std::max(0.f, pr / pet) + 0.6f * wetness[i];
            temperature[i] = t;
            precipitation[i] = pr;
            aridity[i] = ai;

            const float sl = slope[i];
            const float alpine = 1.f - smoothstep(p.treeline - 2.5f, p.treeline + 1.5f, t);
            const float r = std::max(smoothstep(0.6f, 1.2f, sl), alpine * smoothstep(0.15f, 0.55f, sl));
            rock[i] = saturate(r + 0.15f * noise::fbm(wx / 700.f, wz / 700.f, 3, seed + 92) * smoothstep(0.3f, 0.6f, sl));

            float f = smoothstep(0.3f, 0.95f, ai);
            f *= smoothstep(p.treeline - 1.f, p.treeline + 2.f, t);
            f *= 1.f - smoothstep(0.9f, 1.5f, sl);
            f *= 1.f - 0.8f * rock[i];
            // glades and stands: forests are patchy even untouched
            const float patch = noise::fbm(wx / 2200.f, wz / 2200.f, 4, seed + 93);
            f *= saturate(0.72f + 0.6f * patch);
            f = saturate(f * p.forest_cover + 0.25f * wetness[i] * smoothstep(4.f, 9.f, t));
            if (terrain.water_kind[i] != WATER_NONE) f = 0.f;
            forest_potential[i] = f;
        }
    });
    build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}
