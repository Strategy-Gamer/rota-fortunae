#pragma once

#include "../utility/FixedDecimal.h"

#include <cstdint>
#include <vector>

namespace rota::core { class Hasher; }

namespace rota::economy {

struct LocationSecularCycle {
    // Indexed by LocationID.

    void initialize(std::uint32_t location_count);

    std::vector<Fixed64> commoner_satisfaction; // with society at large, not with the government
    std::vector<Fixed64> elite_satisfaction;
    std::vector<Fixed64> effective_radicalism; // active faction radicalism as it shows here, after suppression
    std::vector<Fixed64> local_violence;       // faction-driven political violence here, after suppression
    std::vector<Fixed64> security;
    std::vector<Fixed64> fertility; // share of the way from the lowest birth rate to the highest

    void clear();
    void feed_hash(rota::core::Hasher& h) const;

    // Every field with its starting value: initialize, clear and the hash all read this list
    template <typename Self, typename F>
    static void for_each_field(Self& s, F&& f) {
        f(s.commoner_satisfaction, Fixed64(1));
        f(s.elite_satisfaction, Fixed64(1));
        f(s.effective_radicalism, Fixed64());
        f(s.local_violence, Fixed64());
        f(s.security, Fixed64(1));
        f(s.fertility, Fixed64(1));
    }
};
static_assert(sizeof(LocationSecularCycle) == 6 * sizeof(std::vector<int>), "a new field goes in for_each_field");

}
