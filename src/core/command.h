#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace rota::core { struct World; }

namespace rota::core::Command {

/*
Command.h

GDScript builds command payloads (UI, debug tools), the network orders them, and C++ executes them
one by one. This header owns what commands exist.
*/

// Every command: name, ID, handler, and the payload fields it reads (bools arrive as 0/1).
// The IDs are a contract with GDScript, saves and replays: never renumber or reuse one, and keep
// each in its domain's range. SimWorld binds the names as CMD_* constants.
#define ROTA_COMMANDS(X) \
    /* Time controls (10-19); 10 is reserved, see CMD_TOGGLE_CLOCK */ \
    X(CMD_STEP_CLOCK,          11, cmd_step_clock) \
    X(CMD_TOGGLE_PAUSE,        12, cmd_toggle_pause,       "paused_state") \
    X(CMD_SET_GAME_SPEED,      13, cmd_set_game_speed,     "speed") \
    X(CMD_ADD_DATE,            14, cmd_add_date,           "years", "days") \
    X(CMD_SET_DATE,            15, cmd_set_date,           "year", "day") \
    /* Locations (20-199) */ \
    X(CMD_SET_LOCATION_OWNER,  20, cmd_set_location_owner, "location_id", "country_id") \
    /* Countries (200-299) */ \
    X(CMD_CONCEDE_FACTION,    200, cmd_concede_faction,    "country_id", "aim") \
    X(CMD_INJECT_GRIEVANCE,   201, cmd_inject_grievance,   "country_id", "aim", "amount_milli")
    /* Civilizations (300-399); in-game commands (1000+) */

enum CommandType : std::int32_t {
    CMD_NONE = 0,
    CMD_TOGGLE_CLOCK = 10, // reserved: no handler, and not bound for GDScript
#define ROTA_COMMAND_ID(name, id, ...) name = id,
    ROTA_COMMANDS(ROTA_COMMAND_ID)
#undef ROTA_COMMAND_ID
};

using Payload = std::map<std::string, std::int32_t>;

inline constexpr std::size_t MAX_FIELDS = 3;
using Fields = std::array<const char*, MAX_FIELDS>; // unused slots are null

// A payload as a handler sees it: only the fields its command declares
class Args {
public:
    Args(const Payload& payload, const Fields& declared) : payload_(payload), declared_(declared) {}
    std::optional<std::int32_t> operator[](const char* key) const;

private:
    const Payload& payload_;
    const Fields& declared_;
};

using Handler = bool (*)(World&, int actor_civ, const Args&);

#define ROTA_COMMAND_DECLARE(name, id, handler, ...) bool handler(World& world, int actor_civ, const Args& args);
ROTA_COMMANDS(ROTA_COMMAND_DECLARE)
#undef ROTA_COMMAND_DECLARE

struct Spec {
    CommandType type;
    const char* name;
    Handler handler;
    Fields fields;
};

inline constexpr Spec COMMANDS[] = {
#define ROTA_COMMAND_SPEC(name, id, handler, ...) { name, #name, &handler, { __VA_ARGS__ } },
    ROTA_COMMANDS(ROTA_COMMAND_SPEC)
#undef ROTA_COMMAND_SPEC
};

constexpr bool ids_unique() {
    for (const Spec& a : COMMANDS) {
        if (a.type == CMD_NONE || a.type == CMD_TOGGLE_CLOCK) return false;
        for (const Spec& b : COMMANDS) {
            if (&a != &b && a.type == b.type) return false;
        }
    }
    return true;
}
static_assert(ids_unique(), "two commands share an ID, or one took a reserved ID");

enum class Result : std::uint8_t {
    Accepted,
    UnknownCommand,
    UnknownField, // the payload has a field its command doesn't declare
    Rejected,     // the handler refused: a missing or invalid field, or the rules forbid it
};

const char* describe(Result result);

Result execute_command(World& world, int actor_civ, int type, const Payload& payload);

const Spec* find(int type);

}
