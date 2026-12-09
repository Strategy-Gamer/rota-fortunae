#include "core/invariants.h"

#include "core/world.h"

#include <cstdarg>
#include <cstdio>

namespace rota::core {

namespace {

using rota::countries::CountryID;
using rota::countries::INVALID_COUNTRY_ID;
using rota::map::LocationID;

std::string fail(const char* format, ...) {
    char buffer[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

bool in_unit(Fixed64 v) {
    return v >= Fixed64() && v <= Fixed64(1);
}

std::string check_sizes(const World& w) {
    const std::size_t locations = w.geography.location_count();
    const std::size_t slots = w.countries.alive.size();
    std::string error;
    const auto expect = [&error](const char* name, std::size_t size, std::size_t want) {
        if (error.empty() && size != want) error = fail("%s has %zu entries, expected %zu", name, size, want);
    };

    rota::countries::CountryStore::for_each_slot_field(w.countries, [&](const auto& values, const auto&, std::uint8_t) {
        expect("a CountryStore field", values.size(), slots);
    });
    rota::countries::CountryState::for_each_field(w.country_state, [&](const auto& values, const auto&) {
        expect("a CountryState field", values.size(), slots);
    });
    expect("country_factions", w.factions.country_factions.size(), slots);

    expect("location_politics", w.location_politics.size(), locations);
    rota::countries::FactionStore::for_each_location_field(w.factions, [&](const auto& values, const auto&) {
        expect("a FactionStore location field", values.size(), locations);
    });
    rota::economy::LocationEconomy::for_each_field(w.location_economy, [&](const auto& values, const auto&) {
        expect("a LocationEconomy field", values.size(), locations);
    });
    rota::economy::LocationSecularCycle::for_each_field(w.location_secular_cycle, [&](const auto& values, const auto&) {
        expect("a LocationSecularCycle field", values.size(), locations);
    });
    return error;
}

std::string check_slots(const World& w) {
    const auto& countries = w.countries;
    const CountryID slots = static_cast<CountryID>(countries.alive.size());

    std::vector<std::uint8_t> freed(slots, 0);
    for (const CountryID id : countries.free_list) {
        if (id >= slots) return fail("free list holds %u, past the %u slots", id, slots);
        if (freed[id]) return fail("free list holds %u twice", id);
        freed[id] = 1;
    }

    for (CountryID id = 0; id < slots; id++) {
        if (countries.marked_destroy[id]) return fail("country %u still marked for destruction between ticks", id);
        if (countries.alive[id] == freed[id]) return fail("country %u is %s", id, freed[id] ? "alive and free" : "dead and not free");
        if (countries.alive[id]) continue;

        bool reset = true;
        rota::countries::CountryStore::for_each_slot_field(countries, [&](const auto& values, const auto& init, std::uint8_t flags) {
            if ((flags & rota::countries::CountryStore::RESET_ON_FREE) && !(values[id] == init)) reset = false;
        });
        if (!reset) return fail("dead country %u was not reset to a new slot's values", id);
    }
    return {};
}

std::string check_politics(const World& w) {
    const auto& countries = w.countries;
    const auto& politics = w.location_politics;
    const CountryID slots = static_cast<CountryID>(countries.alive.size());
    const LocationID locations = w.geography.location_count();

    std::vector<std::uint32_t> owned(slots, 0);
    for (LocationID loc = 0; loc < locations; loc++) {
        const CountryID owner = politics.owner(loc);
        const CountryID occupier = politics.occupier(loc);
        if (owner != INVALID_COUNTRY_ID) {
            if (!countries.is_valid(owner)) return fail("location %u is owned by dead country %u", loc, owner);
            if (!w.geography.is_land(loc)) return fail("sea location %u is owned by %u", loc, owner);
            owned[owner] += 1;
        }
        if (occupier != INVALID_COUNTRY_ID) {
            if (!countries.is_valid(occupier)) return fail("location %u is occupied by dead country %u", loc, occupier);
            if (owner == INVALID_COUNTRY_ID || countries.rebels_against[occupier] != owner) {
                return fail("location %u is occupied by %u, which is not its owner %u's rebel side", loc, occupier, owner);
            }
        }
    }

    std::vector<CountryID> rebel_of(slots, INVALID_COUNTRY_ID);
    for (CountryID id = 0; id < slots; id++) {
        if (!countries.alive[id]) continue;
        if (countries.location_count[id] != owned[id]) {
            return fail("country %u counts %u locations but owns %u", id, countries.location_count[id], owned[id]);
        }
        const LocationID capital = countries.capital[id];
        if (capital != rota::map::INVALID_LOCATION_ID && (capital >= locations || politics.owner(capital) != id)) {
            return fail("country %u's capital %u is not its own", id, capital);
        }

        const CountryID target = countries.rebels_against[id];
        if (target == INVALID_COUNTRY_ID) continue;
        if (!countries.is_valid(target)) return fail("rebel side %u fights dead country %u", id, target);
        if (countries.rebels_against[target] != INVALID_COUNTRY_ID) return fail("rebel side %u fights rebel side %u", id, target);
        if (owned[id] != 0) return fail("rebel side %u owns %u locations", id, owned[id]);
        if (rebel_of[target] != INVALID_COUNTRY_ID) return fail("country %u has two rebel sides, %u and %u", target, rebel_of[target], id);
        rebel_of[target] = id;
    }
    return {};
}

std::string check_values(const World& w) {
    const auto& countries = w.countries;
    const auto& state = w.country_state;
    const CountryID slots = static_cast<CountryID>(countries.alive.size());

    for (CountryID id = 0; id < slots; id++) {
        if (!countries.alive[id]) continue;
        if (!in_unit(state.legitimacy[id])) return fail("country %u legitimacy %lld outside [0, 1]", id, (long long)state.legitimacy[id].raw_value());
        if (!in_unit(state.patronage_boost[id])) return fail("country %u patronage_boost outside [0, 1]", id);
        if (!in_unit(state.land_reform_level[id])) return fail("country %u land_reform_level outside [0, 1]", id);
        if (state.treasury[id] < Fixed64()) return fail("country %u treasury is negative", id);
        if (state.phase[id] > rota::countries::PHASE_FRACTURE) return fail("country %u phase %u is not a phase", id, state.phase[id]);
        for (const rota::countries::FactionState& f : w.factions.country_factions[id]) {
            if (!in_unit(f.radicalism)) return fail("country %u has a faction with radicalism outside [0, 1]", id);
            if (f.grievance < Fixed64()) return fail("country %u has a faction with negative grievance", id);
            if (f.activity > rota::countries::ACTIVITY_REBELLION) return fail("country %u has a faction with activity %u", id, f.activity);
        }
    }

    // Rounding in the share update can push a class's sum past 1 by a raw unit per aim
    const Fixed64 share_cap = Fixed64(1) + Fixed64::from_raw(rota::countries::FACTION_AIM_COUNT);
    const auto shares_ok = [share_cap](const std::array<Fixed64, rota::countries::FACTION_AIM_COUNT>& shares) {
        Fixed64 sum;
        for (const Fixed64 s : shares) {
            if (s < Fixed64()) return false;
            sum += s;
        }
        return sum <= share_cap;
    };

    const auto& eco = w.location_economy;
    const auto& cyc = w.location_secular_cycle;
    const auto& fac = w.factions;
    const LocationID locations = w.geography.location_count();
    for (LocationID loc = 0; loc < locations; loc++) {
        if (!shares_ok(fac.commoner_support[loc]) || !shares_ok(fac.elite_support[loc])) {
            return fail("location %u faction shares are negative or sum past 1", loc);
        }
        if (fac.commoner_exhaustion[loc] < Fixed64() || fac.elite_exhaustion[loc] < Fixed64()) return fail("location %u exhaustion is negative", loc);
        if (!in_unit(cyc.commoner_satisfaction[loc]) || !in_unit(cyc.elite_satisfaction[loc])) return fail("location %u satisfaction outside [0, 1]", loc);
        if (!in_unit(cyc.security[loc])) return fail("location %u security outside [0, 1]", loc);
        if (!in_unit(cyc.fertility[loc])) return fail("location %u fertility outside [0, 1]", loc);
        if (!in_unit(cyc.effective_radicalism[loc])) return fail("location %u effective radicalism outside [0, 1]", loc);
        if (cyc.local_violence[loc] < Fixed64()) return fail("location %u local violence is negative", loc);
        if (eco.commoner_wealth[loc] < Fixed64() || eco.elite_wealth[loc] < Fixed64()) return fail("location %u wealth is negative", loc);
    }
    return {};
}

}

std::string check_invariants(const World& world) {
    std::string error = check_sizes(world);
    if (error.empty()) error = check_slots(world);
    if (error.empty()) error = check_politics(world);
    if (error.empty()) error = check_values(world);
    return error;
}

}
