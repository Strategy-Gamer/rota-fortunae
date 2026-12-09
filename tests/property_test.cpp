// Properties over random worlds and random commands, valid and not:
// - every invariant holds after every year and every accepted command
// - a rejected command leaves the state hash unchanged
// - the same seed and commands give the same hash
// - advancing a years then b years equals advancing a + b
// - the invariant checker reports a corrupted world
//
// Built and run by tools/check.py. By hand, from the repo root:
//   g++ -std=c++17 -O2 -fno-exceptions -Isrc -Itests tests/property_test.cpp src/{core,countries,economy,map,queries,scenario,time,utility}/*.cpp -o property_test
// Exit code = number of failures.

#include "test_world.h"

#include "core/command.h"
#include "core/hash.h"
#include "core/invariants.h"
#include "countries/country_systems.h"
#include "scenario/random_scenario.h"
#include "time/time_progression.h"

#include <cstdio>
#include <string>
#include <vector>

using rota::core::World;
namespace cmd = rota::core::Command;
namespace rc = rota::countries;

static int g_pass = 0, g_fail = 0;

static void expect(bool cond, const std::string& what) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        if (g_fail <= 20) std::printf("FAIL: %s\n", what.c_str());
    }
}

static constexpr int SEEDS = 48;
static constexpr std::uint32_t YEARS = 200;

// What the random play reached, so a pass means the properties were exercised
struct Coverage {
    std::vector<int> accepted_types;
    int years_with_rebels = 0;
    int countries_destroyed = 0;
};
static Coverage g_coverage;

static void build(World& w, std::uint64_t seed) {
    rota::core::Rng r{ seed * 0x9E3779B97F4A7C15ULL + 1 };
    const std::uint32_t width = 6 + r.below(11);
    const std::uint32_t height = 5 + r.below(8);
    test_world::build_grid(w, width, height, seed);
    rota::scenario::generate_random_scenario(w, seed, 1 + r.below(8));
}

// A value drawn around the edges of what's valid, so both sides of every check are hit
static std::int32_t around(rota::core::Rng& r, std::int32_t lo, std::int32_t hi) {
    return lo - 2 + static_cast<std::int32_t>(r.below(static_cast<std::uint32_t>(hi - lo + 5)));
}

struct Draw {
    int type;
    cmd::Payload payload;
};

static Draw random_command(const World& w, rota::core::Rng& r) {
    static const int TYPES[] = {
        cmd::CMD_NONE, cmd::CMD_TOGGLE_CLOCK, cmd::CMD_STEP_CLOCK, cmd::CMD_TOGGLE_PAUSE, cmd::CMD_SET_GAME_SPEED,
        cmd::CMD_ADD_DATE, cmd::CMD_SET_DATE, cmd::CMD_SET_LOCATION_OWNER, cmd::CMD_CONCEDE_FACTION,
        cmd::CMD_INJECT_GRIEVANCE, 9999, -1,
    };
    Draw d{ TYPES[r.below(sizeof(TYPES) / sizeof(TYPES[0]))], {} };
    const std::int32_t slots = static_cast<std::int32_t>(w.countries.alive.size());
    const std::int32_t locations = static_cast<std::int32_t>(w.geography.location_count());
    const std::int32_t year = static_cast<std::int32_t>(w.calendar.get_year());
    const auto put = [&](const char* key, std::int32_t lo, std::int32_t hi) {
        if (r.below(10) != 0) d.payload[key] = around(r, lo, hi); // sometimes missing
    };
    switch (d.type) {
    case cmd::CMD_TOGGLE_PAUSE: put("paused_state", 0, 1); break;
    case cmd::CMD_SET_GAME_SPEED: put("speed", 1, 5); break;
    case cmd::CMD_ADD_DATE: put("years", 0, 1); put("days", 0, 40); break;
    case cmd::CMD_SET_DATE: put("year", 1, year + 2); put("day", 0, static_cast<std::int32_t>(rota::time::YEAR_LENGTH) - 1); break;
    case cmd::CMD_SET_LOCATION_OWNER: put("location_id", 0, locations - 1); put("country_id", 0, slots - 1); break;
    case cmd::CMD_CONCEDE_FACTION: put("country_id", 0, slots - 1); put("aim", 0, rc::FACTION_AIM_COUNT - 1); break;
    case cmd::CMD_INJECT_GRIEVANCE: put("country_id", 0, slots - 1); put("aim", 0, rc::FACTION_AIM_COUNT - 1); put("amount_milli", -200, 1000); break;
    default: put("anything", 0, 1); break;
    }
    if (r.below(20) == 0) d.payload["undeclared"] = 0;
    return d;
}

static std::string describe(const Draw& d) {
    std::string s = "command " + std::to_string(d.type) + " {";
    for (const auto& [key, value] : d.payload) s += " " + key + "=" + std::to_string(value);
    return s + " }";
}

// Plays YEARS years with random commands between them; returns the final hash
static std::uint64_t play(std::uint64_t seed, bool check) {
    World w;
    build(w, seed);
    rota::core::Rng r{ seed ^ 0xC0FFEEULL };
    const std::string tag = "seed " + std::to_string(seed);

    if (check) expect(rota::core::check_invariants(w).empty(), tag + " start: " + rota::core::check_invariants(w));
    for (std::uint32_t y = 0; y < YEARS; y++) {
        const std::uint32_t commands = r.below(4);
        for (std::uint32_t i = 0; i < commands; i++) {
            const Draw d = random_command(w, r);
            const std::uint64_t before = rota::core::state_hash(w);
            const bool accepted = cmd::execute_command(w, 0, d.type, d.payload) == cmd::Result::Accepted;
            if (!check) continue;
            if (!accepted) {
                expect(rota::core::state_hash(w) == before, tag + ": rejected " + describe(d) + " changed the state");
            } else {
                g_coverage.accepted_types.push_back(d.type);
                const std::string broken = rota::core::check_invariants(w);
                expect(broken.empty(), tag + ": after " + describe(d) + ": " + broken);
            }
        }
        rota::time::TimeProgression::advance_years(w, 1);
        if (check) {
            for (rc::CountryID id = 0; id < w.countries.alive.size(); id++) {
                if (w.countries.is_valid(id) && w.countries.rebels_against[id] != rc::INVALID_COUNTRY_ID) {
                    g_coverage.years_with_rebels++;
                    break;
                }
            }
            const std::string broken = rota::core::check_invariants(w);
            expect(broken.empty(), tag + " year " + std::to_string(w.calendar.get_year()) + ": " + broken);
        }
    }
    if (check) g_coverage.countries_destroyed += static_cast<int>(w.countries.dead_countries.size());
    return rota::core::state_hash(w);
}

static void test_random_play() {
    for (std::uint64_t seed = 0; seed < SEEDS; seed++) {
        const std::uint64_t first = play(seed, true);
        expect(play(seed, false) == first, "seed " + std::to_string(seed) + ": the same commands gave a different hash");
    }

    const Coverage& c = g_coverage;
    for (const int type : { cmd::CMD_STEP_CLOCK, cmd::CMD_TOGGLE_PAUSE, cmd::CMD_SET_GAME_SPEED, cmd::CMD_ADD_DATE, cmd::CMD_SET_DATE,
                            cmd::CMD_SET_LOCATION_OWNER, cmd::CMD_CONCEDE_FACTION, cmd::CMD_INJECT_GRIEVANCE }) {
        int n = 0;
        for (const int t : c.accepted_types) n += t == type;
        expect(n > 0, "coverage: no command " + std::to_string(type) + " was ever accepted");
    }
    expect(c.years_with_rebels > 0, "coverage: no civil war raised a rebel side");
    expect(c.countries_destroyed > 0, "coverage: no country was destroyed");
    std::printf("coverage: %zu commands accepted, %d years with a rebel side, %d countries destroyed\n",
                c.accepted_types.size(), c.years_with_rebels, c.countries_destroyed);
}

static void test_split_advance() {
    for (std::uint64_t seed = 0; seed < 4; seed++) {
        World whole;
        build(whole, seed);
        World split = whole;
        rota::time::TimeProgression::advance_years(whole, 70);
        rota::time::TimeProgression::advance_years(split, 23);
        rota::time::TimeProgression::advance_years(split, 47);
        expect(rota::core::state_hash(whole) == rota::core::state_hash(split), "seed " + std::to_string(seed) + ": 23 + 47 years differs from 70");
    }
}

static void test_checker_sees_corruption() {
    World base;
    build(base, 2);
    rota::time::TimeProgression::advance_years(base, 10);
    rc::CountryID c = 0;
    while (!base.countries.is_valid(c)) c++;
    rota::map::LocationID loc = 0;
    while (base.location_politics.owner(loc) != c) loc++;
    expect(rota::core::check_invariants(base).empty(), "checker: the base world is already broken");

    World w = base;
    w.countries.location_count[c] += 1;
    expect(!rota::core::check_invariants(w).empty(), "checker: missed a wrong location_count");

    w = base;
    rc::set_occupier(w, loc, c);
    expect(!rota::core::check_invariants(w).empty(), "checker: missed an owner occupying its own land");

    w = base;
    w.country_state.legitimacy[c] = rota::Fixed64(2);
    expect(!rota::core::check_invariants(w).empty(), "checker: missed legitimacy above 1");

    w = base;
    w.factions.commoner_support[loc][0] = rota::Fixed64(1);
    w.factions.commoner_support[loc][1] = rota::milli(10);
    expect(!rota::core::check_invariants(w).empty(), "checker: missed faction shares summing past 1");

    w = base;
    w.countries.free_list.push_back(c);
    expect(!rota::core::check_invariants(w).empty(), "checker: missed a live country on the free list");
}

int main() {
    test_checker_sees_corruption();
    test_split_advance();
    test_random_play();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
