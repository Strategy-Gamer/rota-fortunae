#include "time_progression.h"

#include "economy/secular_cycle_system.h"
#include "../core/world.h"
#include "../utility/FixedDecimal.h"
#include "../countries/country_systems.h"

#ifdef ROTA_CHECKED
#include "../core/invariants.h"

#include <cstdio>
#include <cstdlib>
#endif

namespace rota::time {
void TimeProgression::step_tick(rota::core::World& world){
    world.synch_clock.step();
    on_tick(world);
}
void TimeProgression::on_tick(rota::core::World& world){
    uint32_t days_advanced = world.calendar.advance();

    // Advance through each day incrementally
    // Doing this as you can account for each day, month, and year tick 
    // without knowing the internals of how days/months/years work.
    for(uint32_t i = 0; i < days_advanced; i++){
        advance_day(world);
    }
}
void TimeProgression::advance_years(rota::core::World& world, uint32_t years){
    const uint32_t target_year = world.calendar.get_year() + years;
    while(world.calendar.get_year() < target_year){
        advance_day(world);
    }
}
void TimeProgression::advance_day(rota::core::World& world){
    //uint32_t curr_month = world.calendar.get_month();
    uint32_t curr_year = world.calendar.get_year();

    world.calendar.add_date(0, 1); // Increment calendar day
    on_daily(world);

    // TODO: Monthly
    // if(curr_month != world.calendar.get_month())
    // on_monthly(world);

    if(curr_year != world.calendar.get_year()) {
        on_yearly(world);
        world.render_dirty |= rota::core::DIRTY_ALL;
    }

    rota::countries::destroy_countries(world); // last, so no system sees a slot freed mid-day

#ifdef ROTA_CHECKED
    if (curr_year != world.calendar.get_year()) {
        const std::string error = rota::core::check_invariants(world);
        if (!error.empty()) {
            std::fprintf(stderr, "invariant broken in year %u: %s\n", world.calendar.get_year(), error.c_str());
            std::abort();
        }
    }
#endif
}
void TimeProgression::on_daily(rota::core::World& world){
    return;
}
void TimeProgression::on_monthly(rota::core::World& world){
    return;
}
void TimeProgression::on_yearly(rota::core::World& world){
    rota::economy::run_secular_cycle(world);
}

}
