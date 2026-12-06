#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "../utility/FixedDecimal.h"
#include "../countries/countries.h"
#include "../countries/factions.h"

namespace rota::core { struct World; }

namespace rota::queries {
struct FactionSummary {
    std::uint8_t aim = 0;
    std::uint8_t active = 0;
    std::uint8_t activity = 0;
    std::uint8_t in_rebellion = 0;
    Fixed64 commoner_support;
    Fixed64 elite_support;
    Fixed64 radicalism;
    Fixed64 political_influence;
};

struct CountrySummary {
    std::uint32_t   location_count;
    std::uint32_t   occupied;           // owned locations someone else holds
    std::uint32_t   generation;         // with the ID, the country's permanent key
    std::int32_t    rebels_against;     // -1 unless this is a rebel side
    std::uint64_t   population;         // commoners + elites
    std::uint64_t   elites;
    std::uint64_t   capacity;           // people its land supports
    Fixed64         wealth;
    Fixed64         wealth_per_capita;  // Derived

    // Secular-cycle & domestic politics read-outs
    std::uint8_t    phase;
    Fixed64         population_pressure;
    Fixed64         elite_overproduction;
    Fixed64         commoner_satisfaction; // commoner-weighted
    Fixed64         elite_satisfaction;    // elite-weighted
    Fixed64         radicalism;            // structural turmoil propensity
    Fixed64         effective_radicalism;  // active faction radicalism, commoner-weighted after suppression
    Fixed64         legitimacy;
    Fixed64         resilience;
    Fixed64         exhaustion;            // commoner-weighted conflict exhaustion
    Fixed64         treasury;
    Fixed64         patronage_boost;
    Fixed64         land_reform_level;
    std::uint32_t   active_crises;      // bit per CrisisType
    std::array<FactionSummary, rota::countries::FACTION_AIM_COUNT> factions;
};

// Every country's summary from one pass over the locations, indexed by CountryID (dead slots zeroed)
std::vector<CountrySummary> build_country_summaries(const rota::core::World& world);
}
