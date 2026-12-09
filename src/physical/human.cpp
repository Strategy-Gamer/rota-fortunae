#include "human.h"

#include <cmath>

namespace rota::physical {

namespace {
constexpr float PI = 3.14159265f;

int houses_needed(float population, const HumanParams& p, float era) {
    const float pph = p.people_per_house * (population > 3000.f ? 1.6f : 1.f) * (era >= 3.f ? 1.4f : 1.f);
    return static_cast<int>(std::ceil(population / pph));
}
}

float settlement_radius(float population, const HumanParams& p, float era) {
    const float plot_area = p.house_spacing * p.house_spacing * 1.6f;
    return std::sqrt(static_cast<float>(houses_needed(population, p, era)) * plot_area * 2.2f / PI) + 60.f;
}

std::uint8_t crop_pair(float T, float ai, float wet, float sl, float a, float era) {
    int c1 = CROP_GRAIN, c2 = CROP_BARLEY;
    if (T > 20.f && ai > 1.0f) {
        c1 = sl > 0.12f ? CROP_TEA : (wet > 0.35f ? CROP_RICE : CROP_SUGARCANE);
        c2 = CROP_MAIZE;
    } else if (ai < 0.3f) {
        c1 = CROP_GRAIN;
        c2 = CROP_ORCHARD;
    } else if (T > 12.5f) {
        if (sl > 0.09f) {
            c1 = CROP_OLIVE;
            c2 = CROP_VINEYARD;
        } else if (wet > 0.6f && sl < 0.012f && era >= 1.f) {
            c1 = era >= 2.5f ? CROP_COTTON : CROP_RICE;
            c2 = CROP_GRAIN;
        } else {
            c1 = CROP_GRAIN;
            c2 = sl > 0.035f ? CROP_VINEYARD : (a < 0.6f ? CROP_GARDEN : CROP_BARLEY);
        }
    } else if (T > 6.f) {
        c1 = CROP_GRAIN;
        c2 = wet > 0.5f ? CROP_HAY : (sl > 0.08f ? CROP_ORCHARD : CROP_BARLEY);
        if (era >= 3.f && T > 9.f) c2 = CROP_MAIZE;
    } else {
        c1 = CROP_HAY;
        c2 = CROP_BARLEY;
    }
    return static_cast<std::uint8_t>(c1 | (c2 << 4));
}

}
