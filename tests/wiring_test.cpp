// Store wiring: every field of every store reaches the state hash, World::clear leaves nothing
// behind, a reused country slot starts fresh, and every bound command ID has a handler.
//
// Built and run by tools/check.py. By hand, from the repo root:
//   g++ -std=c++17 -O2 -fno-exceptions -Isrc -Itests tests/wiring_test.cpp src/{core,countries,economy,map,queries,scenario,time,utility}/*.cpp -o wiring_test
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
#include <type_traits>

using rota::Fixed64;
using rota::core::World;
namespace rc = rota::countries;
namespace re = rota::economy;

static int g_pass = 0, g_fail = 0;

static void expect(bool cond, const char* what, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL: %s %s\n", what, detail.c_str());
    }
}

template <typename T> struct is_array : std::false_type {};
template <typename T, std::size_t N> struct is_array<std::array<T, N>> : std::true_type {};

// A different value of the same type; for arrays, their first element changes
template <typename T>
void perturb(T& v) {
    if constexpr (std::is_same_v<T, Fixed64>) v = Fixed64::from_raw(v.raw_value() + 1);
    else if constexpr (std::is_integral_v<T>) v = static_cast<T>(v ^ 1);
    else if constexpr (std::is_same_v<T, std::string>) v += "x";
    else if constexpr (is_array<T>::value) perturb(v[0]);
    else if constexpr (std::is_same_v<T, rc::Crisis>) perturb(v.age);
    else if constexpr (std::is_same_v<T, rc::FactionState>) perturb(v.grievance);
    else static_assert(sizeof(T) == 0, "teach perturb this type");
}

// Same digest when fed the same way: equality for the hashed struct types
template <typename T>
bool same(const T& a, const T& b) {
    rota::core::Hasher ha, hb;
    using rota::core::feed_value;
    using rc::feed_value;
    feed_value(ha, a);
    feed_value(hb, b);
    return ha.value() == hb.value();
}

static void build(World& w, std::uint64_t seed, std::uint32_t years) {
    test_world::build_grid(w, 14, 10, seed);
    rota::scenario::generate_random_scenario(w, seed, 5);
    rota::time::TimeProgression::advance_years(w, years);
}

static rc::CountryID first_alive(const World& w) {
    for (rc::CountryID id = 0; id < w.countries.alive.size(); id++) {
        if (w.countries.is_valid(id)) return id;
    }
    return rc::INVALID_COUNTRY_ID;
}

static rota::map::LocationID first_owned(const World& w) {
    for (rota::map::LocationID loc = 0; loc < w.geography.location_count(); loc++) {
        if (w.location_politics.owner(loc) != rc::INVALID_COUNTRY_ID) return loc;
    }
    return rota::map::INVALID_LOCATION_ID;
}

// Changes field `k` of a store's field list at `index` in a copy, and reports whether the hash moved
template <typename Store, typename ForEach>
void each_field_moves_hash(const World& base, Store World::* store, ForEach for_each, std::size_t index, const char* name) {
    const std::uint64_t before = rota::core::state_hash(base);
    std::size_t field_count = 0;
    for_each(base.*store, [&](const auto&, const auto&) { field_count++; });
    for (std::size_t k = 0; k < field_count; k++) {
        World w = base;
        std::size_t i = 0;
        for_each(w.*store, [&](auto& values, const auto&) {
            if (i++ == k) perturb(values[index]);
        });
        expect(rota::core::state_hash(w) != before, name, "field " + std::to_string(k) + " is not in the hash");
    }
}

static void test_hash_covers_every_field() {
    World base;
    build(base, 7, 30);
    const rc::CountryID c = first_alive(base);
    const rota::map::LocationID loc = first_owned(base);
    if (c == rc::INVALID_COUNTRY_ID || loc == rota::map::INVALID_LOCATION_ID) {
        expect(false, "hash coverage", "scenario left no country to perturb");
        return;
    }
    const std::uint64_t before = rota::core::state_hash(base);

    each_field_moves_hash(base, &World::country_state,
        [](auto& s, auto&& f) { rc::CountryState::for_each_field(s, f); }, c, "CountryState");
    each_field_moves_hash(base, &World::factions,
        [](auto& s, auto&& f) { rc::FactionStore::for_each_location_field(s, f); }, loc, "FactionStore");
    each_field_moves_hash(base, &World::location_economy,
        [](auto& s, auto&& f) { re::LocationEconomy::for_each_field(s, f); }, loc, "LocationEconomy");
    each_field_moves_hash(base, &World::location_secular_cycle,
        [](auto& s, auto&& f) { re::LocationSecularCycle::for_each_field(s, f); }, loc, "LocationSecularCycle");

    {
        World w = base;
        perturb(w.factions.country_factions[c][0]);
        expect(rota::core::state_hash(w) != before, "FactionStore", "country_factions is not in the hash");
    }

    // Only the fields marked HASHED reach the hash; the others are derived or presentation
    std::size_t field_count = 0;
    rc::CountryStore::for_each_slot_field(base.countries, [&](const auto&, const auto&, std::uint8_t) { field_count++; });
    for (std::size_t k = 0; k < field_count; k++) {
        World w = base;
        std::size_t i = 0;
        bool hashed = false;
        rc::CountryStore::for_each_slot_field(w.countries, [&](auto& values, const auto&, std::uint8_t flags) {
            if (i++ != k) return;
            perturb(values[c]);
            hashed = (flags & rc::CountryStore::HASHED) != 0;
        });
        const bool moved = rota::core::state_hash(w) != before;
        expect(moved == hashed, "CountryStore", "field " + std::to_string(k) + (hashed ? " is not in the hash" : " is hashed but not marked HASHED"));
    }
    {
        World w = base;
        w.countries.free_list.push_back(c);
        expect(rota::core::state_hash(w) != before, "CountryStore", "free_list is not in the hash");
    }

    {
        World w = base;
        rota::map::LocationID other = loc;
        while (other < w.geography.location_count() && (!w.geography.is_land(other) || w.location_politics.owner(other) == c)) other++;
        if (other < w.geography.location_count()) {
            rc::set_location_owner(w, other, c);
            rota::core::Hasher h_before, h_after; // its own digest: the write also clears hashed faction support
            base.location_politics.feed_hash(h_before);
            w.location_politics.feed_hash(h_after);
            expect(h_after.value() != h_before.value(), "LocationPolitics", "owner is not in its hash");
        }
    }
    {
        World w = base;
        rc::set_occupier(w, loc, c);
        expect(rota::core::state_hash(w) != before, "LocationPolitics", "occupier is not in the hash");
    }
    {
        World w = base;
        w.seed ^= 1;
        expect(rota::core::state_hash(w) != before, "World", "seed is not in the hash");
    }
    {
        World w = base;
        w.calendar.add_date(0, 1);
        expect(rota::core::state_hash(w) != before, "Calendar", "the date is not in the hash");
    }
    {
        World w = base;
        w.synch_clock.step();
        expect(rota::core::state_hash(w) != before, "SynchClock", "the tick is not in the hash");
    }
}

// A cleared world must behave exactly like one never used, including in stores the hash skips
static void test_clear_equals_fresh() {
    World used;
    build(used, 3, 60);
    used.clear();
    World fresh;
    expect(rota::core::state_hash(used) == rota::core::state_hash(fresh), "clear", "a cleared world hashes differently from a new one");
    expect(used.render_dirty == 0 && used.cycle_ledger.countries.empty(), "clear", "presentation or derived state survived clear");

    build(used, 11, 40);
    build(fresh, 11, 40);
    expect(rota::core::state_hash(used) == rota::core::state_hash(fresh), "clear", "a reused world diverges from a new one");
}

static void test_reused_slot_starts_fresh() {
    World w;
    build(w, 5, 20);
    const rc::CountryID c = first_alive(w);
    if (c == rc::INVALID_COUNTRY_ID) {
        expect(false, "reused slot", "scenario left no country");
        return;
    }
    rc::CountryState::for_each_field(w.country_state, [c](auto& values, const auto&) { perturb(values[c]); });
    for (rc::FactionState& f : w.factions.country_factions[c]) perturb(f);

    rc::mark_destroy_country(w, c);
    rc::destroy_countries(w);
    expect(rota::core::check_invariants(w).empty(), "reused slot", "invariants broken after destroying a country: " + rota::core::check_invariants(w));

    const rc::CountryID reused = rc::create_country(w, "Reused", 0x123456, w.calendar.get_year());
    expect(reused == c, "reused slot", "the freed slot was not reused");
    std::size_t k = 0;
    rc::CountryState::for_each_field(w.country_state, [&](const auto& values, const auto& init) {
        expect(same(values[reused], init), "reused slot", "CountryState field " + std::to_string(k) + " kept the dead country's value");
        k++;
    });
    for (const rc::FactionState& f : w.factions.country_factions[reused]) {
        expect(same(f, rc::FactionState{}), "reused slot", "a faction kept the dead country's state");
    }
}

// A misspelt field must fail loudly, not run the command with that field missing
static void test_commands_refuse_undeclared_fields() {
    namespace cmd = rota::core::Command;
    World w;
    build(w, 3, 5);
    const std::uint64_t before = rota::core::state_hash(w);
    for (const cmd::Spec& c : cmd::COMMANDS) {
        expect(cmd::execute_command(w, 0, c.type, { { "undeclared", 1 } }) == cmd::Result::UnknownField, "commands",
               std::string(c.name) + " ran with an undeclared field");
    }
    expect(cmd::execute_command(w, 0, cmd::CMD_TOGGLE_CLOCK, {}) == cmd::Result::UnknownCommand, "commands",
           "the reserved CMD_TOGGLE_CLOCK has a handler");
    expect(rota::core::state_hash(w) == before, "commands", "a refused command changed the state");
}

int main() {
    test_hash_covers_every_field();
    test_clear_equals_fresh();
    test_reused_slot_starts_fresh();
    test_commands_refuse_undeclared_fields();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
