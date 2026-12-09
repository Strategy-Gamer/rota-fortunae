#pragma once

#include <cstdint>

#include "../utility/FixedDecimal.h"
#include "../map/geography.h"
#include "../countries/countries.h"

namespace rota::core { struct World; }

namespace rota::queries {
struct LocationSummary {
    std::uint64_t   population;         // commoners + elites
    std::uint64_t   commoners;
    std::uint64_t   elites;
    std::uint64_t   capacity;           // people its land supports
    Fixed64         wealth;
    Fixed64         wealth_per_capita;  // Derived
    Fixed64         population_density; // commoners per head of carrying capacity
    Fixed64         elite_positions;    // its land's plus its elites' share of the owner's, as last year's cycle shared them
    Fixed64         elite_overproduction; // the E gauge for this location
    Fixed64         commoner_satisfaction;
    Fixed64         elite_satisfaction;
    Fixed64         effective_radicalism; // active faction radicalism here, after suppression
    Fixed64         local_violence;       // faction-driven political violence here, after suppression
    Fixed64         commoner_exhaustion;
    Fixed64         elite_exhaustion;
    Fixed64         security;
    Fixed64         control;            // its owner's, 1 at the capital
    std::int32_t    owner_country;      // -1 = unowned
    std::int32_t    controller;         // who holds it: the owner unless occupied; -1 = unowned
};
LocationSummary build_location_summary(const rota::core::World& world, rota::map::LocationID loc);

// The state positions per control-weighted elite that last year's cycle gave a country; zero before
// its first year
Fixed64 last_state_share(const rota::core::World& world, rota::countries::CountryID country);
}
