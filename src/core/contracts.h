#pragma once

#include "core/command.h"
#include "core/rng.h"
#include "core/world.h"
#include "countries/country_state.h"
#include "countries/factions.h"
#include "map/map_modes.h"

#include <cstddef>
#include <cstdint>

// Every integer the sim shares with GDScript, saves or replays. SimWorld binds GDSCRIPT_CONSTANTS by
// these names; tools/contracts/contracts.txt records every value, and check.py fails if one changes.

namespace rota::core {

struct NamedConstant {
    const char* group;
    const char* name;
    std::int64_t value;
};

inline constexpr NamedConstant GDSCRIPT_CONSTANTS[] = {
    { "RenderDirty", "DIRTY_ALL", DIRTY_ALL },
    { "RenderDirty", "DIRTY_POLITICAL", DIRTY_POLITICAL },

    // CMD_TOGGLE_CLOCK is reserved and unbound
    { "CommandType", "CMD_NONE", Command::CMD_NONE },
    { "CommandType", "CMD_STEP_CLOCK", Command::CMD_STEP_CLOCK },
    { "CommandType", "CMD_TOGGLE_PAUSE", Command::CMD_TOGGLE_PAUSE },
    { "CommandType", "CMD_SET_GAME_SPEED", Command::CMD_SET_GAME_SPEED },
    { "CommandType", "CMD_ADD_DATE", Command::CMD_ADD_DATE },
    { "CommandType", "CMD_SET_DATE", Command::CMD_SET_DATE },
    { "CommandType", "CMD_SET_LOCATION_OWNER", Command::CMD_SET_LOCATION_OWNER },
    { "CommandType", "CMD_CONCEDE_FACTION", Command::CMD_CONCEDE_FACTION },
    { "CommandType", "CMD_INJECT_GRIEVANCE", Command::CMD_INJECT_GRIEVANCE },

    { "MapMode", "MAP_LOCATION_COLOR", static_cast<std::int64_t>(rota::map::MapMode::LocationColor) },
    { "MapMode", "MAP_POLITICAL", static_cast<std::int64_t>(rota::map::MapMode::Political) },
    { "MapMode", "MAP_PHASE", static_cast<std::int64_t>(rota::map::MapMode::Phase) },
    { "MapMode", "MAP_RADICALISM", static_cast<std::int64_t>(rota::map::MapMode::Radicalism) },
    { "MapMode", "MAP_POPULATION_PRESSURE", static_cast<std::int64_t>(rota::map::MapMode::PopulationPressure) },
    { "MapMode", "MAP_ELITE_OVERPRODUCTION", static_cast<std::int64_t>(rota::map::MapMode::EliteOverproduction) },
    { "MapMode", "MAP_LEGITIMACY", static_cast<std::int64_t>(rota::map::MapMode::Legitimacy) },
    { "MapMode", "MAP_CONTROL", static_cast<std::int64_t>(rota::map::MapMode::Control) },
    { "MapMode", "MAP_WAR", static_cast<std::int64_t>(rota::map::MapMode::War) },
    { "MapMode", "MAP_SATISFACTION", static_cast<std::int64_t>(rota::map::MapMode::Satisfaction) },

    { "Phase", "PHASE_PROSPERITY", rota::countries::PHASE_PROSPERITY },
    { "Phase", "PHASE_STRAIN", rota::countries::PHASE_STRAIN },
    { "Phase", "PHASE_FRACTURE", rota::countries::PHASE_FRACTURE },

    { "CrisisType", "CRISIS_REVOLT", rota::countries::CRISIS_REVOLT },
    { "CrisisType", "CRISIS_CIVIL_WAR", rota::countries::CRISIS_CIVIL_WAR },
    { "CrisisType", "CRISIS_COUP", rota::countries::CRISIS_COUP },

    { "FactionAim", "AIM_EXPAND_ELITE_POSITIONS", rota::countries::AIM_EXPAND_ELITE_POSITIONS },
    { "FactionAim", "AIM_LAND_REFORM", rota::countries::AIM_LAND_REFORM },
    { "FactionAim", "AIM_CHANGE_REGIME", rota::countries::AIM_CHANGE_REGIME },

    { "FactionActivity", "ACTIVITY_NONE", rota::countries::ACTIVITY_NONE },
    { "FactionActivity", "ACTIVITY_ADVOCACY", rota::countries::ACTIVITY_ADVOCACY },
    { "FactionActivity", "ACTIVITY_PROTEST", rota::countries::ACTIVITY_PROTEST },
    { "FactionActivity", "ACTIVITY_VIOLENCE", rota::countries::ACTIVITY_VIOLENCE },
    { "FactionActivity", "ACTIVITY_REBELLION", rota::countries::ACTIVITY_REBELLION },
};

// Not bound for GDScript, but renumbering one changes every draw it keys
inline constexpr NamedConstant DRAW_STREAMS[] = {
    { "Stream", "STREAM_POPULATION", STREAM_POPULATION },
    { "Stream", "STREAM_ELITES", STREAM_ELITES },
    { "Stream", "STREAM_CRISIS_ROLL", STREAM_CRISIS_ROLL },
    { "Stream", "STREAM_CRISIS_DURATION", STREAM_CRISIS_DURATION },
    { "Stream", "STREAM_CRISIS_COMMONERS", STREAM_CRISIS_COMMONERS },
    { "Stream", "STREAM_FRONT_TAKE", STREAM_FRONT_TAKE },
    { "Stream", "STREAM_CONCESSION", STREAM_CONCESSION },
    { "Stream", "STREAM_REBELLION_ROLL", STREAM_REBELLION_ROLL },
    { "Stream", "STREAM_REBELLION_DURATION", STREAM_REBELLION_DURATION },
    { "Stream", "STREAM_COUP_ROLL", STREAM_COUP_ROLL },
};

constexpr bool same_name(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

constexpr std::size_t group_size(const char* group) {
    std::size_t n = 0;
    for (const NamedConstant& c : GDSCRIPT_CONSTANTS) n += same_name(c.group, group) ? 1 : 0;
    return n;
}

static_assert(group_size("MapMode") == static_cast<std::size_t>(rota::map::MapMode::Count), "bind every map mode");
static_assert(group_size("CrisisType") == rota::countries::CRISIS_COUNT, "bind every crisis type");
static_assert(group_size("FactionAim") == rota::countries::FACTION_AIM_COUNT, "bind every faction aim");
static_assert(group_size("FactionActivity") == rota::countries::ACTIVITY_REBELLION + 1, "bind every faction activity");

}
