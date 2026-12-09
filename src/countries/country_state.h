#pragma once

#include "countries.h"
#include "../utility/FixedDecimal.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rota::core { class Hasher; }

namespace rota::countries {

enum Phase : std::uint8_t {
    PHASE_PROSPERITY = 0,
    PHASE_STRAIN = 1,
    PHASE_FRACTURE = 2
};

// Crisis slots kept with stable IDs for SimWorld/UI.
// CRISIS_REVOLT is retired (replaced by faction Violence/Rebellion); CIVIL_WAR and COUP are driven by factions.
enum CrisisType : std::uint8_t {
    CRISIS_REVOLT = 0,
    CRISIS_CIVIL_WAR = 1,
    CRISIS_COUP = 2,
    CRISIS_COUNT = 3
};

struct Crisis {
    std::uint8_t active = 0;
    std::uint32_t age = 0;
    std::uint32_t duration = 0;
    std::uint32_t cooldown = 0;
    Fixed64 intensity;
};

// Includes gameplay state about countries
struct CountryState{
    // Indexed by CountryID, reset in lockstep with CountryStore slots.

    std::vector<Fixed64> legitimacy;
    std::vector<Fixed64> radicalism; // structural turmoil propensity (feeds Satisfaction lag independently of war exhaustion)
    std::vector<Fixed64> treasury;
    std::vector<Fixed64> state_positions; // military + funded patronage, from this year's budget
    std::vector<std::uint8_t> phase;
    std::vector<Fixed64> patronage_boost;    // [0, 1] from Expand Elite Positions concessions
    std::vector<Fixed64> land_reform_level;  // [0, 1] from Land Reform concessions
    std::vector<std::uint32_t> rebellion_cooldown;
    std::vector<std::uint32_t> rebel_coalition_mask; // bitmask of FactionAim participating in active civil war
    std::vector<std::array<Crisis, CRISIS_COUNT>> crises;

    void reset(CountryID id); // grows the arrays to cover a newly allocated slot

    void clear();
    void feed_hash(rota::core::Hasher& h) const;

    // Every field with a new slot's value: reset, clear and the hash all read this list
    template <typename Self, typename F>
    static void for_each_field(Self& s, F&& f) {
        f(s.legitimacy, Fixed64(1));
        f(s.radicalism, Fixed64());
        f(s.treasury, Fixed64());
        f(s.state_positions, Fixed64());
        f(s.phase, std::uint8_t{ PHASE_PROSPERITY });
        f(s.patronage_boost, Fixed64());
        f(s.land_reform_level, Fixed64());
        f(s.rebellion_cooldown, std::uint32_t{ 0 });
        f(s.rebel_coalition_mask, std::uint32_t{ 0 });
        f(s.crises, std::array<Crisis, CRISIS_COUNT>{});
    }
};
static_assert(sizeof(CountryState) == 10 * sizeof(std::vector<int>), "a new field goes in for_each_field");

void feed_value(rota::core::Hasher& h, const Crisis& c);

}
