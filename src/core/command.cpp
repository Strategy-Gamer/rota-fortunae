#include "command.h"
#include "world.h"
#include "../time/time_progression.h"
#include "../countries/country_systems.h"
#include "../countries/factions.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rota::core::Command {
    namespace {
        bool declares(const Fields& fields, const char* key) {
            for (const char* f : fields) {
                if (f != nullptr && std::strcmp(f, key) == 0) return true;
            }
            return false;
        }
    }

std::optional<std::int32_t> Args::operator[](const char* key) const {
#ifdef ROTA_CHECKED
    if (!declares(declared_, key)) {
        std::fprintf(stderr, "a command handler read '%s', which its row in ROTA_COMMANDS doesn't declare\n", key);
        std::abort();
    }
#endif
    const auto it = payload_.find(key);
    if (it == payload_.end()) return std::nullopt;
    return it->second;
}

const char* describe(Result result) {
    switch (result) {
    case Result::Accepted: return "accepted";
    case Result::UnknownCommand: return "unknown command";
    case Result::UnknownField: return "a payload field the command doesn't declare";
    case Result::Rejected: return "rejected";
    }
    return "";
}

const Spec* find(int type) {
    for (const Spec& spec : COMMANDS) {
        if (spec.type == type) return &spec;
    }
    return nullptr;
}

Result execute_command(World& world, int actor_civ, int type, const Payload& payload) {
    const Spec* spec = find(type);
    if (spec == nullptr) return Result::UnknownCommand;
    for (const auto& [key, value] : payload) {
        if (!declares(spec->fields, key.c_str())) return Result::UnknownField;
    }
    return spec->handler(world, actor_civ, Args(payload, spec->fields)) ? Result::Accepted : Result::Rejected;
}

bool cmd_step_clock(World& world, int actor_civ, const Args& args){
    rota::time::TimeProgression::step_tick(world);
    return true;
}

bool cmd_toggle_pause(World& world, int actor_civ, const Args& args){
    const auto paused_state = args["paused_state"];
    if(!paused_state) return false;

    world.calendar.set_paused(*paused_state != 0);

    return true;
}

bool cmd_set_game_speed(World& world, int actor_civ, const Args& args){
    const auto speed = args["speed"];
    if(!speed || *speed < 1) return false;

    world.calendar.set_tick_multiplier(static_cast<uint32_t>(*speed));

    return true;
}

bool cmd_add_date(World& world, int actor_civ, const Args& args){
    // No checking if years/days exist b/c by default it's zero
    const std::int32_t years = args["years"].value_or(0);
    const std::int32_t days = args["days"].value_or(0);
    if(years < 0 || days < 0) return false;

    if(years == 0 && days == 0) return true; // Billions must acknowledge that Nothing Ever Happens

    world.calendar.add_date(
        static_cast<uint32_t>(years),
        static_cast<uint32_t>(days)
    );

    return true;
}

bool cmd_set_date(World& world, int actor_civ, const Args& args){
    const auto year = args["year"];
    const auto day = args["day"];
    if(!year || !day || *year < 1 || *day < 0 || *day >= static_cast<std::int32_t>(rota::time::YEAR_LENGTH)) return false;

    world.calendar.set_date(
        static_cast<uint32_t>(*year),
        static_cast<uint32_t>(*day)
    );

    return true;
}

bool cmd_set_location_owner(World& world, int actor_civ, const Args& args){
    const auto country_id = args["country_id"];
    const auto location_id = args["location_id"];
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

bool cmd_concede_faction(World& world, int actor_civ, const Args& args){
    const auto country_id = args["country_id"];
    const auto aim = args["aim"];
    if (!country_id || !aim || *country_id < 0 || *aim < 0 || *aim >= rota::countries::FACTION_AIM_COUNT) return false;
    return rota::countries::enact_faction_concession(
        world,
        static_cast<rota::countries::CountryID>(*country_id),
        static_cast<rota::countries::FactionAim>(*aim)
    );
}

bool cmd_inject_grievance(World& world, int actor_civ, const Args& args){
    const auto country_id = args["country_id"];
    const auto aim = args["aim"];
    const auto amount_milli = args["amount_milli"];
    if (!country_id || !aim || !amount_milli || *country_id < 0 || *aim < 0 || *aim >= rota::countries::FACTION_AIM_COUNT) return false;
    return rota::countries::inject_faction_grievance(
        world,
        static_cast<rota::countries::CountryID>(*country_id),
        static_cast<rota::countries::FactionAim>(*aim),
        rota::milli(*amount_milli)
    );
}
}
