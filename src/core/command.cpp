#include "command.h"
#include "world.h"
#include "../time/time_progression.h"
#include "../countries/country_systems.h"
#include "../countries/factions.h"

#include <optional>
#include <unordered_map>

namespace rota::core::Command {
    namespace{
        using ExecuteFn = bool(*)(rota::core::World&, int, const Payload&);

        // Registry to link enum to function
        const std::unordered_map<int, ExecuteFn> k_handlers = {
            { CMD_STEP_CLOCK,              &cmd_step_clock },
            { CMD_TOGGLE_PAUSE,            &cmd_toggle_pause },
            { CMD_SET_GAME_SPEED,          &cmd_set_game_speed },
            { CMD_ADD_DATE,                &cmd_add_date },
            { CMD_SET_DATE,                &cmd_set_date },
            { CMD_SET_LOCATION_OWNER,      &cmd_set_location_owner },
            { CMD_CONCEDE_FACTION,         &cmd_concede_faction },
            { CMD_INJECT_GRIEVANCE,        &cmd_inject_grievance }
        };

        std::optional<std::int32_t> field(const Payload& payload, const char* key){
            const auto it = payload.find(key);
            if (it == payload.end()) return std::nullopt;
            return it->second;
        }
    }

bool execute_command(rota::core::World& world, int actor_civ, int type, const Payload& payload){
    auto it = k_handlers.find(type);
    if (it == k_handlers.end()) return false;
    return it->second(world, actor_civ, payload);
}

bool is_command(int type) {
    return k_handlers.find(type) != k_handlers.end();
}

int handler_count() {
    return static_cast<int>(k_handlers.size());
}

bool cmd_step_clock(rota::core::World& world, int actor_civ, const Payload& payload){
    rota::time::TimeProgression::step_tick(world);
    return true;
}

bool cmd_toggle_pause(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto paused_state = field(payload, "paused_state");
    if(!paused_state) return false;

    world.calendar.set_paused(*paused_state != 0);

    return true;
}

bool cmd_set_game_speed(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto speed = field(payload, "speed");
    if(!speed || *speed < 1) return false;

    world.calendar.set_tick_multiplier(static_cast<uint32_t>(*speed));

    return true;
}

bool cmd_add_date(rota::core::World& world, int actor_civ, const Payload& payload){
    // No checking if years/days exist b/c by default it's zero
    const std::int32_t years = field(payload, "years").value_or(0);
    const std::int32_t days = field(payload, "days").value_or(0);
    if(years < 0 || days < 0) return false;

    if(years == 0 && days == 0) return true; // Billions must acknowledge that Nothing Ever Happens

    world.calendar.add_date(
        static_cast<uint32_t>(years),
        static_cast<uint32_t>(days)
    );

    return true;
}

bool cmd_set_date(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto year = field(payload, "year");
    const auto day = field(payload, "day");
    if(!year || !day || *year < 1 || *day < 0 || *day >= static_cast<std::int32_t>(rota::time::YEAR_LENGTH)) return false;

    world.calendar.set_date(
        static_cast<uint32_t>(*year),
        static_cast<uint32_t>(*day)
    );

    return true;
}

bool cmd_set_location_owner(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto country_id = field(payload, "country_id");
    const auto location_id = field(payload, "location_id");
    if(!country_id || !location_id) return false;

    if(*location_id < 0 || !world.geography.is_valid_location(static_cast<rota::map::LocationID>(*location_id))) return false;

    if(*country_id < 0){
        rota::countries::set_location_owner(
            world,
            static_cast<rota::map::LocationID>(*location_id),
            rota::countries::INVALID_COUNTRY_ID
        );
        return true;
    }

    if(!world.countries.is_valid(static_cast<rota::countries::CountryID>(*country_id))) return false;
    if(world.countries.rebels_against[*country_id] != rota::countries::INVALID_COUNTRY_ID) return false; // rebel sides own nothing
    if(!world.geography.is_land(static_cast<rota::map::LocationID>(*location_id))) return false;

    rota::countries::set_location_owner(
        world,
        static_cast<rota::map::LocationID>(*location_id),
        static_cast<rota::countries::CountryID>(*country_id)
    );
    return true;
}

bool cmd_concede_faction(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto country_id = field(payload, "country_id");
    const auto aim = field(payload, "aim");
    if (!country_id || !aim || *country_id < 0 || *aim < 0 || *aim >= rota::countries::FACTION_AIM_COUNT) return false;
    return rota::countries::enact_faction_concession(
        world,
        static_cast<rota::countries::CountryID>(*country_id),
        static_cast<rota::countries::FactionAim>(*aim)
    );
}

bool cmd_inject_grievance(rota::core::World& world, int actor_civ, const Payload& payload){
    const auto country_id = field(payload, "country_id");
    const auto aim = field(payload, "aim");
    const auto amount_milli = field(payload, "amount_milli");
    if (!country_id || !aim || !amount_milli || *country_id < 0 || *aim < 0 || *aim >= rota::countries::FACTION_AIM_COUNT) return false;
    return rota::countries::inject_faction_grievance(
        world,
        static_cast<rota::countries::CountryID>(*country_id),
        static_cast<rota::countries::FactionAim>(*aim),
        rota::milli(*amount_milli)
    );
}
}