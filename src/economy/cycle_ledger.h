#pragma once

#include "../countries/factions.h"
#include "../utility/FixedDecimal.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rota::economy {

// What last year's secular cycle did to one country: every flow into and out of its commoners and
// elites, in people before rounding to whole heads, and the readings its rules ran on.
struct CycleRecord {
    Fixed64 births;
    Fixed64 natural_deaths;   // the base death rate and child mortality
    Fixed64 crisis_deaths;    // reserved (0 now that CRISIS_REVOLT is retired)
    Fixed64 war_deaths;       // fronts and pillage

    Fixed64 elite_births;
    Fixed64 promotions;
    Fixed64 demotions;
    Fixed64 attrition;          // political violence
    Fixed64 elite_crisis_deaths; // coup culls
    Fixed64 elite_war_deaths;

    // Commoner-weighted means, as the phase reads them; elite satisfaction is elite-weighted
    Fixed64 wage;
    Fixed64 immiseration;
    Fixed64 security;
    Fixed64 commoner_satisfaction;
    Fixed64 commoner_satisfaction_target;
    Fixed64 elite_satisfaction;
    Fixed64 elite_satisfaction_target;
    Fixed64 radicalism;          // structural turmoil propensity (country stock)
    Fixed64 radicalism_target;
    Fixed64 effective_radicalism; // active faction radicalism after suppression
    Fixed64 violence;            // faction-driven local political violence after suppression
    Fixed64 exhaustion;          // commoner-weighted population conflict exhaustion
    Fixed64 resilience;          // derived state resilience against rebellion
    Fixed64 overproduction;      // elites over baseline positions
    Fixed64 felt_overproduction; // elites over funded positions
    Fixed64 state_share;         // state positions per control-weighted elite, as the cycle shared them out
    Fixed64 army_shortfall;
    Fixed64 patronage_boost;
    Fixed64 land_reform_level;

    std::uint8_t concessions = 0;   // bitmask of FactionAim conceded this year
    std::uint8_t coup_new = 0;
    std::uint8_t civil_war_new = 0;
    std::array<rota::countries::FactionRecord, rota::countries::FACTION_AIM_COUNT> factions{};
};

// Derived: rewritten every year and never read by the sim, so it is not hashed
struct CycleLedger {
    std::vector<CycleRecord> countries; // indexed by CountryID; zero for countries without land

    void clear() { countries.clear(); }
};

}
