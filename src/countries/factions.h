#pragma once

#include "countries/countries.h"
#include "map/geography.h"
#include "utility/FixedDecimal.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rota::core {
class Hasher;
struct World;
}

namespace rota::countries {

// Concrete domestic political aims. Stable integer IDs (bound in SimWorld).
enum FactionAim : std::uint8_t {
    AIM_EXPAND_ELITE_POSITIONS = 0,
    AIM_LAND_REFORM = 1,
    AIM_CHANGE_REGIME = 2,
    FACTION_AIM_COUNT = 3
};

// What a faction is currently doing (non-sequential escalation/de-escalation).
enum FactionActivity : std::uint8_t {
    ACTIVITY_NONE = 0,
    ACTIVITY_ADVOCACY = 1,
    ACTIVITY_PROTEST = 2,
    ACTIVITY_VIOLENCE = 3,
    ACTIVITY_REBELLION = 4
};

struct FactionState {
    std::uint8_t active = 0;
    std::uint8_t activity = ACTIVITY_NONE;
    std::uint8_t in_rebellion = 0;
    Fixed64 radicalism;
    Fixed64 grievance; // issue-specific grievance (e.g. scandal/controversy), decays over time
    std::uint32_t years_active = 0;
    std::uint32_t concession_cooldown = 0;
};

struct FactionRecord {
    std::uint8_t active = 0;
    std::uint8_t activity = ACTIVITY_NONE;
    std::uint8_t in_rebellion = 0;
    Fixed64 commoner_support;
    Fixed64 elite_support;
    Fixed64 radicalism;
    Fixed64 radicalism_target;
    Fixed64 political_influence;
    Fixed64 revolutionary_power;
    Fixed64 exhaustion;
};

// Authoritative faction state: per-country factions + per-location exclusive class support & exhaustion.
struct FactionStore {
    // Indexed by CountryID, reset in lockstep with CountryStore slots.
    std::vector<std::array<FactionState, FACTION_AIM_COUNT>> country_factions;

    // Indexed by LocationID. Exclusive shares per class: sum over aims <= 1; remainder is unaligned.
    std::vector<std::array<Fixed64, FACTION_AIM_COUNT>> commoner_support;
    std::vector<std::array<Fixed64, FACTION_AIM_COUNT>> elite_support;

    // Population-level conflict exhaustion: survives faction dissolution and regime change.
    std::vector<Fixed64> commoner_exhaustion;
    std::vector<Fixed64> elite_exhaustion;
    // Hysteresis switches (0/1): activate suppression once exhaustion crosses EXHAUST_ON until it decays below EXHAUST_OFF.
    std::vector<std::uint8_t> commoner_exhausted;
    std::vector<std::uint8_t> elite_exhausted;

    void initialize_locations(std::uint32_t location_count);
    void reset_country(CountryID id);
    void clear_location_support(rota::map::LocationID loc);
    void clear();
    void feed_hash(rota::core::Hasher& h) const;

    // Every per-location field with its starting value: initialize, clear and the hash read this list
    template <typename Self, typename F>
    static void for_each_location_field(Self& s, F&& f) {
        f(s.commoner_support, std::array<Fixed64, FACTION_AIM_COUNT>{});
        f(s.elite_support, std::array<Fixed64, FACTION_AIM_COUNT>{});
        f(s.commoner_exhaustion, Fixed64());
        f(s.elite_exhaustion, Fixed64());
        f(s.commoner_exhausted, std::uint8_t{ 0 });
        f(s.elite_exhausted, std::uint8_t{ 0 });
    }
};
static_assert(sizeof(FactionStore) == 7 * sizeof(std::vector<int>), "a new field goes in for_each_location_field or the country fields");

void feed_value(rota::core::Hasher& h, const FactionState& f);

struct FactionYearInput {
    const std::vector<Fixed64>& wage;    // per LocationID
    const std::vector<Fixed64>& control; // per LocationID
    std::vector<std::int64_t> locations;
    std::vector<std::int64_t> workers;
    std::vector<std::int64_t> elites;
    std::vector<Fixed64> state_share;
    std::vector<Fixed64> felt_overproduction;
    std::vector<Fixed64> mean_wage;
    std::vector<Fixed64> suppression_per_worker;
    std::vector<Fixed64> resilience;
    std::vector<Fixed64> army_shortfall;
};

struct FactionYearOutput {
    std::vector<Fixed64> effective_radicalism_sum;
    std::vector<Fixed64> violence_sum;
    std::vector<Fixed64> exhaustion_sum;
    std::vector<Fixed64> elite_keep; // from coups this year, 1 otherwise
    std::vector<std::uint8_t> concessions;
    std::vector<std::uint8_t> coup_new;
    std::vector<std::uint8_t> civil_war_new;
    std::vector<std::array<FactionRecord, FACTION_AIM_COUNT>> records;
};

bool aims_compatible(FactionAim a, FactionAim b);

// A faction's weight in ordinary politics, from its national shares of each class
Fixed64 political_influence(Fixed64 elite_support, Fixed64 commoner_support);
bool aim_eligible(const rota::core::World& w, CountryID c, FactionAim aim);

// Enacts a faction's demand using country policy/legitimacy mechanics; returns false if inapplicable.
bool enact_faction_concession(rota::core::World& w, CountryID c, FactionAim aim);

// Injects an issue-specific grievance into a faction (for events, commands, and tests).
bool inject_faction_grievance(rota::core::World& w, CountryID c, FactionAim aim, Fixed64 amount);

// Updates faction support, lifecycle, radicalism, activity, AI concessions, coups, rebellion
// ignition, local radicalism/violence, and violence-driven exhaustion.
FactionYearOutput run_factions(rota::core::World& w, const FactionYearInput& in);

// Called by civil_war.cpp during fighting and when a civil war terminates.
void add_war_exhaustion(rota::core::World& w, rota::map::LocationID loc, Fixed64 commoner_add, Fixed64 elite_add);
void apply_civil_war_aftermath(rota::core::World& w, CountryID c, bool rebel_won, bool gov_won);

}
