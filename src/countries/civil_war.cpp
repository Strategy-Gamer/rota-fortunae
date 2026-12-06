#include "countries/civil_war.h"

#include "core/rng.h"
#include "core/world.h"
#include "countries/country_systems.h"
#include "countries/factions.h"
#include "utility/packed_color.h"

#include <algorithm>
#include <cstdint>

namespace rota::countries {

namespace {

using rota::map::LocationID;
using rota::map::LocationKind;

const Fixed64 ZERO;
const Fixed64 ONE(1);

// Per war-year, scaled by the war's intensity. Armies are raised everywhere, so elites fall across
// the whole country, and most of all where a front changes hands.
const Fixed64 WAR_ELITE_LOSS = milli(15);
const Fixed64 SACK_ELITE_LOSS = milli(80);
const Fixed64 WAR_TREASURY_DRAIN = milli(100); // share of treasury burned per war-year at full intensity

// Per war-year where the armies are, scaled by the place's mobilization
const Fixed64 FRONT_COMMONER_LOSS = milli(12);
const Fixed64 FRONT_SECURITY_LOSS = milli(300);
const Fixed64 PILLAGE_COMMONER_LOSS = milli(5); // behind the rebels' lines, where their armies live off the land

// Territorial uprising from faction coalition support vs local government control & resilience
const Fixed64 LOC_REVOLT_ELITE_W = milli(700);
const Fixed64 LOC_REVOLT_COMMONER_W = milli(350);
const Fixed64 LOC_REVOLT_MIN_SUPPORT = milli(140); // low-control locations with negligible support never join
const Fixed64 LOC_HOLD_BASE = milli(320);          // control's baseline hold even at zero resilience
const Fixed64 LOC_REVOLT_ADJ_BONUS = milli(140);   // adjacency to revolting territory helps uprisings cluster

// War-driven population exhaustion (builds locally where fighting and mobilization occur)
const Fixed64 WAR_EXHAUST_ELITE = milli(55);
const Fixed64 FRONT_EXHAUST_COMMONER = milli(120);
const Fixed64 FRONT_EXHAUST_ELITE = milli(110);
const Fixed64 PILLAGE_EXHAUST_COMMONER = milli(50);

const Fixed64 FRONT_TAKE = milli(500); // chance a front falls, times the enemy's share of strength
const Fixed64 WAR_COMMONER_WEIGHT = milli(8); // commoner combat weight per head relative to 1 elite (~125:1)

const std::uint32_t REBEL_COLOR = rota::pack_rgb(0xC0, 0x20, 0x20); // crimson

bool at_war(const rota::core::World& w, CountryID c) {
    return w.country_state.crises[c][CRISIS_CIVIL_WAR].active != 0;
}

Fixed64 intensity(const rota::core::World& w, CountryID c) {
    return w.country_state.crises[c][CRISIS_CIVIL_WAR].intensity;
}

Fixed64 coalition_support_score(const rota::core::World& w, LocationID loc, std::uint32_t mask) {
    Fixed64 e_sup;
    Fixed64 c_sup;
    for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
        if (!(mask & (1U << a))) continue;
        e_sup += w.factions.elite_support[loc][a];
        c_sup += w.factions.commoner_support[loc][a];
    }
    return std::min(ONE, LOC_REVOLT_ELITE_W * e_sup + LOC_REVOLT_COMMONER_W * c_sup);
}

bool touches_revolting(const rota::core::World& w, LocationID loc, CountryID owner, const std::vector<std::uint8_t>& revolting) {
    const auto& g = w.geography;
    const auto& politics = w.location_politics;
    const auto rebel_neighbor = [&](LocationID other) {
        return g.kind[other] == LocationKind::Land && politics.owner_country[other] == owner && revolting[other] != 0;
    };
    for (std::uint32_t i = g.neighbor_offset[loc]; i < g.neighbor_offset[loc + 1]; i++) {
        const LocationID next = g.neighbors[i];
        if (rebel_neighbor(next)) return true;
        if (g.kind[next] != LocationKind::Sea) continue;
        for (std::uint32_t j = g.neighbor_offset[next]; j < g.neighbor_offset[next + 1]; j++) {
            if (rebel_neighbor(g.neighbors[j])) return true;
        }
    }
    return false;
}

// Rebels rise in locations where coalition support & intensity overcome local control and resilience,
// with adjacency clustering. Low-control locations with negligible support never join.
void ignite(
    rota::core::World& w,
    const std::vector<CountryID>& igniting,
    const std::vector<Fixed64>& control,
    const std::vector<Fixed64>& resilience
) {
    if (igniting.empty()) return;
    const auto& politics = w.location_politics;
    const LocationID location_count = w.geography.location_count();
    const CountryID slot_count = static_cast<CountryID>(w.countries.alive.size());

    std::vector<std::uint8_t> igniting_flag(slot_count, 0);
    for (const CountryID c : igniting) igniting_flag[c] = 1;
    const auto igniting_owner = [&](LocationID loc) {
        const CountryID c = politics.owner_country[loc];
        return w.countries.is_valid(c) && igniting_flag[c] ? c : INVALID_COUNTRY_ID;
    };

    std::vector<Fixed64> support(location_count);
    std::vector<Fixed64> pull(location_count);
    std::vector<Fixed64> hold(location_count);
    std::vector<std::uint8_t> revolting(location_count, 0);
    std::vector<std::uint32_t> rising(slot_count, 0);
    std::vector<std::uint32_t> non_cap_locs(slot_count, 0);
    std::vector<LocationID> best_loc(slot_count, rota::map::INVALID_LOCATION_ID);

    // Pass 1: core uprisings where local coalition strength exceeds government hold
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = igniting_owner(loc);
        if (c == INVALID_COUNTRY_ID || loc == w.countries.capital[c]) continue;
        non_cap_locs[c] += 1;

        const std::uint32_t mask = w.country_state.rebel_coalition_mask[c];
        support[loc] = coalition_support_score(w, loc, mask);
        if (support[loc] < LOC_REVOLT_MIN_SUPPORT) continue;

        pull[loc] = support[loc] * intensity(w, c);
        hold[loc] = control[loc] * (LOC_HOLD_BASE + (ONE - LOC_HOLD_BASE) * resilience[c]);

        if (pull[loc] > hold[loc]) {
            revolting[loc] = 1;
            rising[c] += 1;
        }
        const LocationID best = best_loc[c];
        if (best == rota::map::INVALID_LOCATION_ID || pull[loc] > pull[best]) best_loc[c] = loc;
    }

    // Pass 2: geographic clustering (two waves of adjacency bonus for supportive neighbors)
    for (int wave = 0; wave < 2; wave++) {
        std::vector<LocationID> added;
        for (LocationID loc = 0; loc < location_count; loc++) {
            if (revolting[loc]) continue;
            const CountryID c = igniting_owner(loc);
            if (c == INVALID_COUNTRY_ID || loc == w.countries.capital[c]) continue;
            if (support[loc] < LOC_REVOLT_MIN_SUPPORT) continue;
            if (pull[loc] + LOC_REVOLT_ADJ_BONUS > hold[loc] && touches_revolting(w, loc, c, revolting)) {
                added.push_back(loc);
            }
        }
        if (added.empty()) break;
        for (const LocationID loc : added) {
            revolting[loc] = 1;
            rising[politics.owner_country[loc]] += 1;
        }
    }

    std::vector<CountryID> rebels(slot_count, INVALID_COUNTRY_ID);
    for (const CountryID c : igniting) {
        if (rising[c] == 0 && best_loc[c] != rota::map::INVALID_LOCATION_ID) {
            revolting[best_loc[c]] = 1;
            rising[c] = 1;
        }
        if (rising[c] == 0) {
            if (non_cap_locs[c] > 0) {
                // Multi-location country with no province meeting minimal support: abort phantom uprising
                w.country_state.crises[c][CRISIS_CIVIL_WAR].active = 0;
                apply_civil_war_aftermath(w, c, false, true);
            }
            continue;
        }
        rebels[c] = create_country(w, w.countries.names[c] + " Rebels", REBEL_COLOR, w.calendar.get_year());
        w.countries.rebels_against[rebels[c]] = c;
    }

    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = igniting_owner(loc);
        if (c == INVALID_COUNTRY_ID || rebels[c] == INVALID_COUNTRY_ID) continue;
        if (revolting[loc]) {
            w.location_politics.occupier[loc] = rebels[c];
        }
    }
    w.render_dirty |= rota::core::DIRTY_POLITICAL;
}

} // namespace

std::vector<CountryID> rebel_sides(const rota::core::World& w) {
    const CountryID slot_count = static_cast<CountryID>(w.countries.alive.size());
    std::vector<CountryID> rebels(slot_count, INVALID_COUNTRY_ID);
    for (CountryID r = 0; r < slot_count; r++) {
        if (w.countries.is_valid(r) && w.countries.rebels_against[r] != INVALID_COUNTRY_ID) {
            rebels[w.countries.rebels_against[r]] = r;
        }
    }
    return rebels;
}

bool is_front(const rota::core::World& w, LocationID loc) {
    const auto& g = w.geography;
    const auto& politics = w.location_politics;
    const CountryID owner = politics.owner_country[loc];
    const CountryID side = politics.controller(loc);
    const auto enemy = [&](LocationID other) {
        return g.kind[other] == LocationKind::Land && politics.owner_country[other] == owner && politics.controller(other) != side;
    };

    for (std::uint32_t i = g.neighbor_offset[loc]; i < g.neighbor_offset[loc + 1]; i++) {
        const LocationID next = g.neighbors[i];
        if (enemy(next)) return true;
        if (g.kind[next] != LocationKind::Sea) continue;
        for (std::uint32_t j = g.neighbor_offset[next]; j < g.neighbor_offset[next + 1]; j++) {
            if (enemy(g.neighbors[j])) return true;
        }
    }
    return false;
}

WarYear run_civil_wars(
    rota::core::World& w,
    const std::vector<Fixed64>& control,
    const std::vector<Fixed64>& resilience
) {
    auto& politics = w.location_politics;
    auto& eco = w.location_economy;
    const LocationID location_count = w.geography.location_count();
    const std::uint64_t year = w.calendar.get_year();

    WarYear out{ std::vector<Fixed64>(location_count, ONE), std::vector<Fixed64>(location_count, ONE), {} };

    // A civil war whose duration expired ends in a stalemate: occupied land reverts when the rebel tag is swept
    std::vector<CountryID> rebels = rebel_sides(w);
    std::vector<CountryID> igniting;
    for (CountryID c = 0; c < rebels.size(); c++) {
        if (!w.countries.is_valid(c) || w.countries.rebels_against[c] != INVALID_COUNTRY_ID) continue;
        if (rebels[c] != INVALID_COUNTRY_ID && !at_war(w, c)) {
            mark_destroy_country(w, rebels[c]);
            apply_civil_war_aftermath(w, c, false, false);
        } else if (rebels[c] == INVALID_COUNTRY_ID && at_war(w, c)) {
            igniting.push_back(c);
        }
    }
    ignite(w, igniting, control, resilience);

    rebels = rebel_sides(w);
    const CountryID slot_count = static_cast<CountryID>(rebels.size());
    const auto warring = [&](CountryID c) {
        return w.countries.is_valid(c) && w.countries.rebels_against[c] == INVALID_COUNTRY_ID && at_war(w, c);
    };
    const auto fighting = [&](CountryID c) { return warring(c) && rebels[c] != INVALID_COUNTRY_ID; };

    for (CountryID c = 0; c < slot_count; c++) {
        if (!warring(c)) continue;
        w.country_state.treasury[c] = w.country_state.treasury[c] * (ONE - WAR_TREASURY_DRAIN * intensity(w, c));
    }

    // Each side fights with the elites of the land it holds plus a small commoner mobilization share
    std::vector<Fixed64> loyal_strength(slot_count);
    std::vector<Fixed64> rebel_strength(slot_count);
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = politics.owner_country[loc];
        if (!fighting(c)) continue;
        const Fixed64 loc_power = Fixed64(static_cast<std::int64_t>(eco.elites[loc]))
            + WAR_COMMONER_WEIGHT * static_cast<std::int64_t>(eco.commoners[loc]);
        (politics.occupier[loc] == rebels[c] ? rebel_strength : loyal_strength)[c] += loc_power;
    }

    std::vector<LocationID> taken;
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = politics.owner_country[loc];
        if (!warring(c)) continue;
        const Fixed64 x = intensity(w, c);
        out.elite_keep[loc] = ONE - WAR_ELITE_LOSS * x;
        add_war_exhaustion(w, loc, ZERO, WAR_EXHAUST_ELITE * x);
        if (!fighting(c)) continue; // a war no rebels could rise for is fought at court

        const Fixed64 fierceness = std::max(milli(250), w.location_secular_cycle.effective_radicalism[loc]);
        const bool rebel_held = politics.occupier[loc] == rebels[c];
        if (!is_front(w, loc)) {
            if (rebel_held) {
                out.commoner_keep[loc] = ONE - PILLAGE_COMMONER_LOSS * fierceness;
                add_war_exhaustion(w, loc, PILLAGE_EXHAUST_COMMONER * fierceness, ZERO);
            }
            continue;
        }

        out.commoner_keep[loc] = ONE - FRONT_COMMONER_LOSS * fierceness;
        Fixed64& security = w.location_secular_cycle.security[loc];
        security = std::max(ZERO, security - FRONT_SECURITY_LOSS * fierceness);
        add_war_exhaustion(w, loc, FRONT_EXHAUST_COMMONER * fierceness, FRONT_EXHAUST_ELITE * fierceness);

        const Fixed64 total = loyal_strength[c] + rebel_strength[c];
        if (total <= ZERO) continue;
        const Fixed64 enemy_share = (rebel_held ? loyal_strength[c] : rebel_strength[c]) / total;
        if (rota::core::chance(FRONT_TAKE * enemy_share, rota::core::keyed_hash(w.seed, year, rota::core::STREAM_FRONT_TAKE, loc))) {
            taken.push_back(loc);
            out.elite_keep[loc] = out.elite_keep[loc] * (ONE - SACK_ELITE_LOSS * x);
        }
    }
    for (const LocationID loc : taken) { // after every roll, so no front falls twice in a year
        const CountryID c = politics.owner_country[loc];
        politics.occupier[loc] = politics.occupier[loc] == rebels[c] ? INVALID_COUNTRY_ID : rebels[c];
    }
    if (!taken.empty()) w.render_dirty |= rota::core::DIRTY_POLITICAL;

    // The war is decided when the rebels take the capital or hold nothing
    std::vector<std::uint32_t> rebel_held(slot_count, 0);
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = politics.owner_country[loc];
        if (fighting(c) && politics.occupier[loc] == rebels[c]) rebel_held[c] += 1;
    }
    for (CountryID c = 0; c < slot_count; c++) {
        if (!fighting(c)) continue;
        const LocationID capital = w.countries.capital[c];
        const bool capital_taken = capital != rota::map::INVALID_LOCATION_ID && politics.occupier[capital] == rebels[c];
        if (capital_taken || rebel_held[c] == 0) {
            mark_destroy_country(w, rebels[c]);
            out.decided.push_back(c);
            apply_civil_war_aftermath(w, c, capital_taken, !capital_taken);
        }
    }
    return out;
}

}
