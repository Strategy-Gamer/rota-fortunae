#pragma once

#include <cstdint>

namespace rota::physical {

struct HumanParams {
    float village_spacing = 3600.f;    // metres between village sites
    float people_per_village = 640.f;  // rural people per village before another is founded
    float hectares_per_person = 0.9f;  // cultivated land (with fallow) each person needs at medium agriculture
    float pasture_per_person = 0.35f;  // hectares of grazing per person
    float house_spacing = 15.f;        // metres between house plots along a street
    float people_per_house = 6.f;
    float garden_trees = 0.5f;         // trees among the houses
    float field_size = 1.f;            // scales field parcels
    float hedgerows = 0.3f;            // trees along field edges
};

enum BuildingKind : int {
    B_COTTAGE = 0,
    B_HOUSE,
    B_TOWNHOUSE,
    B_VILLA,
    B_BARN,
    B_CHURCH,
    B_TOWER,
    B_WALL,
    B_WAREHOUSE,
    B_FACTORY,
    B_APARTMENT,
    B_WINDMILL,
    B_MINE,
    B_PIER,
    B_CRANE,
    B_TEMPLE,
    B_STATION,
    B_LIGHTHOUSE,
    B_COUNT
};

// Built-up radius of a settlement of this many people.
float settlement_radius(float population, const HumanParams& p, float era);

// Crop classes; the terrain shader draws each with its own colours through the year.
enum Crop : int {
    CROP_GRAIN = 0,
    CROP_BARLEY,
    CROP_VINEYARD,
    CROP_OLIVE,
    CROP_ORCHARD,
    CROP_GARDEN,
    CROP_RICE,
    CROP_COTTON,
    CROP_HAY,
    CROP_MAIZE,
    CROP_SUGARCANE,
    CROP_TEA,
    CROP_COUNT
};

// Primary crop (low nibble) and secondary (high nibble) for the climate, slope and access (hours) of a place.
std::uint8_t crop_pair(float T, float ai, float wet, float slope, float access, float era);

}
