#include "location_summary.h"

#include "../core/world.h"
#include "../countries/control.h"
#include "../economy/secular_cycle_system.h"

namespace rota::queries {

Fixed64 last_state_share(const rota::core::World& world, rota::countries::CountryID country) {
    const auto& ledger = world.cycle_ledger.countries;
    return world.countries.is_valid(country) && country < ledger.size() ? ledger[country].state_share : Fixed64();
}

LocationSummary build_location_summary(const rota::core::World& world, rota::map::LocationID loc){
    const auto& eco = world.location_economy;
    const auto& cyc = world.location_secular_cycle;
    const rota::countries::CountryID owner = world.location_politics.owner(loc);

    const std::vector<Fixed64> control = rota::countries::compute_control(world);
    const Fixed64 state_share = last_state_share(world, owner);

    LocationSummary s;
    s.commoners          = eco.commoners[loc];
    s.elites             = eco.elites[loc];
    s.population         = s.commoners + s.elites;
    s.wealth             = eco.commoner_wealth[loc] + eco.elite_wealth[loc];
    s.wealth_per_capita  = s.population > 0
        ? s.wealth / static_cast<int64_t>(s.population)
        : Fixed64();
    s.capacity           = eco.capacity[loc];
    s.population_density = Fixed64(static_cast<std::int64_t>(s.commoners)) / static_cast<std::int64_t>(s.capacity);
    s.elite_positions    = rota::economy::elite_positions(world, loc, control[loc], state_share, eco.elites[loc]);
    s.elite_overproduction = rota::economy::elite_overproduction_gauge(
        static_cast<std::int64_t>(s.elites) / s.elite_positions);
    s.commoner_satisfaction = cyc.commoner_satisfaction[loc];
    s.elite_satisfaction = cyc.elite_satisfaction[loc];
    s.effective_radicalism = cyc.effective_radicalism[loc];
    s.local_violence     = cyc.local_violence[loc];
    s.commoner_exhaustion = world.factions.commoner_exhaustion[loc];
    s.elite_exhaustion   = world.factions.elite_exhaustion[loc];
    s.security           = cyc.security[loc];
    s.control            = control[loc];
    s.owner_country      = world.countries.is_valid(owner) ? static_cast<std::int32_t>(owner) : -1;
    s.controller         = world.countries.is_valid(owner) ? static_cast<std::int32_t>(world.location_politics.controller(loc)) : -1;
    return s;
}

}
