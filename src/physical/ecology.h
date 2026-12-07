#pragma once

#include "core/grid.h"
#include "terrain.h"

#include <cstdint>

namespace rota::physical {

struct ClimateParams {
    float sea_level_temperature = 15.5f; // annual mean, degrees C
    float lapse_rate = 6.5f;             // degrees C lost per km of altitude
    float precipitation = 520.f;         // mm a year at sea level
    float orographic = 0.5f;             // extra mm a year per metre of altitude
    float rain_shadow = 0.35f;           // contrast between windward and leeward slopes
    float wind_from = 300.f;             // compass degrees the wet wind blows from
    float summer_drought = 0.7f;         // 0 rain all year .. 1 Mediterranean dry summers
    float forest_cover = 1.f;            // scales the natural forest potential
    float treeline = 0.f;                // annual mean temperature where forest gives out
    float riparian = 0.7f;               // how strongly rivers green their banks
    float snowline_shift = 0.f;          // metres added to the snowline
};

struct Ecology {
    Grid<float> temperature;      // annual mean, degrees C
    Grid<float> precipitation;    // mm a year
    Grid<float> aridity;          // precipitation over potential evapotranspiration
    Grid<float> wetness;          // 0..1 riparian and groundwater
    Grid<float> slope;            // rise over run
    Grid<float> rock;             // 0..1 exposed rock
    Grid<float> forest_potential; // 0..1 natural forest without people

    void build(const Terrain& terrain, const ClimateParams& p, std::uint32_t seed);

    double build_ms = 0.0;
};

}
