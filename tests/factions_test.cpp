// Standalone unit & scenario test suite for domestic factions, exhaustion, concessions,
// rebel coalitions, coups, and civil war territory selection.
// Covers docs/rota_fortunae_factions_design.md §12.1, §12.2, and §12.3 on controlled synthetic maps.
//
// Run from repo root:
//   g++ -std=c++17 -O2 -Isrc tests/factions_test.cpp src/core/world.cpp src/core/command.cpp \
//       src/countries/civil_war.cpp src/countries/control.cpp src/countries/countries.cpp \
//       src/countries/country_state.cpp src/countries/country_systems.cpp src/countries/factions.cpp \
//       src/countries/location_politics.cpp src/economy/location_economy.cpp \
//       src/economy/location_secular_cycle.cpp src/economy/secular_cycle_system.cpp \
//       src/map/geography.cpp src/map/map_builder.cpp src/queries/country_summary.cpp \
//       src/queries/location_summary.cpp src/time/calendar.cpp src/time/synch_clock.cpp \
//       src/time/time_progression.cpp src/utility/FixedMath.cpp -o factions_test && ./factions_test
// Exit code = number of failures.

#include "core/command.h"
#include "core/world.h"
#include "countries/civil_war.h"
#include "countries/control.h"
#include "countries/country_systems.h"
#include "countries/factions.h"
#include "economy/secular_cycle_system.h"
#include "queries/country_summary.h"
#include "queries/location_summary.h"
#include "time/time_progression.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using rota::Fixed64;
using rota::milli;
namespace rc = rota::countries;
namespace rm = rota::map;

static int g_pass = 0, g_fail = 0;

static void expect(const char* name, bool cond, const char* detail = "") {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL: %-48s %s\n", name, detail);
    }
}

// Builds a synthetic chain of `n` land locations (0..n-1), spaced `step_km` apart so Control
// decays realistically from capital (loc 0) to frontier (loc n-1).
static void build_chain_world(rota::core::World& w, std::uint32_t n, std::uint32_t step_km, std::uint64_t seed = 42) {
    w.clear();
    w.seed = seed;
    auto& g = w.geography;
    g.width = n;
    g.height = 1;
    g.pixel_location.resize(n);
    g.area.assign(n, 1);
    g.centroid_x.resize(n);
    g.centroid_y.assign(n, 0);
    g.display_color_rgb.resize(n);
    g.kind.assign(n, rm::LocationKind::Land);
    g.terrain.assign(n, rm::Terrain::Grasslands);
    g.neighbor_offset.resize(n + 1, 0);

    for (std::uint32_t i = 0; i < n; i++) {
        g.pixel_location[i] = i;
        g.centroid_x[i] = static_cast<std::int32_t>(i);
        g.display_color_rgb[i] = (i + 1) * 0x010101U;
        g.neighbor_offset[i] = static_cast<std::uint32_t>(g.neighbors.size());
        if (i > 0) {
            g.neighbors.push_back(i - 1);
            g.neighbor_distance.push_back(step_km);
        }
        if (i + 1 < n) {
            g.neighbors.push_back(i + 1);
            g.neighbor_distance.push_back(step_km);
        }
    }
    g.neighbor_offset[n] = static_cast<std::uint32_t>(g.neighbors.size());

    w.location_politics.initialize(n);
    w.location_economy.initialize(n);
    w.location_secular_cycle.initialize(n);
    w.factions.initialize_locations(n);
}

static rc::CountryID add_empire(rota::core::World& w, std::uint32_t n, std::uint32_t commoners, std::uint32_t elites) {
    rc::CountryID c = rc::create_country(w, "Test Empire", 0x3366CC, w.calendar.get_year());
    for (std::uint32_t i = 0; i < n; i++) {
        rc::set_location_owner(w, i, c);
        w.location_economy.commoners[i] = commoners;
        w.location_economy.elites[i] = elites;
    }
    w.countries.capital[c] = 0;
    return c;
}

// 1. Prosperous body politic: factions can exist in Advocacy without radicalizing or hurting Security
static void test_prosperous_body_politic() {
    rota::core::World w;
    build_chain_world(w, 6, 200, 1);
    rc::CountryID c = add_empire(w, 6, 55'000, 2'800);
    w.country_state.legitimacy[c] = milli(900);

    rota::time::TimeProgression::advance_years(w, 8);
    const auto summaries = rota::queries::build_country_summaries(w);
    const auto& s = summaries[c];

    bool any_active = false;
    bool any_violent = false;
    for (const auto& f : s.factions) {
        if (f.active) any_active = true;
        if (f.activity >= rc::ACTIVITY_VIOLENCE) any_violent = true;
    }
    expect("prosperous: stays in Prosperity", s.phase == rc::PHASE_PROSPERITY);
    expect("prosperous: active faction exists", any_active);
    expect("prosperous: no faction is violent", !any_violent);
    expect("prosperous: security remains 1.0", w.location_secular_cycle.security[0] == Fixed64(1));
    expect("prosperous: exhaustion stays 0", s.exhaustion == Fixed64());
}

// 2. Elite competition: high elite overproduction attracts primarily elite support for Expand Elite Positions
static void test_elite_competition() {
    rota::core::World w;
    build_chain_world(w, 6, 300, 2);
    rc::CountryID c = add_empire(w, 6, 55'000, 8'500); // ~2.8x positions, high commoner wages

    rota::time::TimeProgression::advance_years(w, 10);
    const auto summaries = rota::queries::build_country_summaries(w);
    const auto& f_elite = summaries[c].factions[rc::AIM_EXPAND_ELITE_POSITIONS];
    const auto& f_land = summaries[c].factions[rc::AIM_LAND_REFORM];

    expect("elite_comp: Expand Elite Positions active", f_elite.active != 0);
    expect("elite_comp: strong elite support (>30%)", f_elite.elite_support > milli(300));
    expect("elite_comp: elite support >> commoner support", f_elite.elite_support > f_elite.commoner_support * 5);
    expect("elite_comp: Expand Elites > Land Reform elites", f_elite.elite_support > f_land.elite_support);
}

// 3. Popular immiseration: crowded commoners & low wages attract commoner support for Land Reform
static void test_popular_immiseration() {
    rota::core::World w;
    build_chain_world(w, 6, 200, 3);
    rc::CountryID c = add_empire(w, 6, 105'000, 2'200); // crowded land, low elites

    rota::time::TimeProgression::advance_years(w, 8);
    const auto summaries = rota::queries::build_country_summaries(w);
    const auto& f_land = summaries[c].factions[rc::AIM_LAND_REFORM];

    expect("immiseration: Land Reform active", f_land.active != 0);
    expect("immiseration: strong commoner support (>35%)", f_land.commoner_support > milli(350));
    expect("immiseration: commoner support >> elite support", f_land.commoner_support > f_land.elite_support * 4);
}

// 4. Political controversy: high Satisfaction + issue grievance -> Protest without Security loss or secular crisis
static void test_political_controversy() {
    rota::core::World w;
    build_chain_world(w, 6, 200, 4);
    rc::CountryID c = add_empire(w, 6, 50'000, 2'000);
    w.country_state.legitimacy[c] = milli(880);

    // Hold a scandal/grievance on Change Regime for 5 years
    bool saw_protest = false;
    Fixed64 min_sec(1);
    for (int y = 0; y < 5; y++) {
        rota::core::Command::execute_command(w, 0, rota::core::Command::CMD_INJECT_GRIEVANCE,
            {{"country_id", static_cast<int>(c)}, {"aim", rc::AIM_CHANGE_REGIME}, {"amount_milli", 420}});
        rota::time::TimeProgression::advance_years(w, 1);
        const auto& f = w.factions.country_factions[c][rc::AIM_CHANGE_REGIME];
        if (f.activity == rc::ACTIVITY_PROTEST) saw_protest = true;
        for (std::uint32_t loc = 0; loc < 6; loc++) min_sec = std::min(min_sec, w.location_secular_cycle.security[loc]);
    }
    const Fixed64 peak_rad = w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism;

    // Remove grievance and let it subside
    w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].grievance = Fixed64();
    rota::time::TimeProgression::advance_years(w, 10);
    const Fixed64 after_rad = w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism;

    expect("controversy: faction reaches Protest", saw_protest);
    expect("controversy: Security stays 1.0 during protest", min_sec == Fixed64(1));
    expect("controversy: stays in Prosperity", w.country_state.phase[c] == rc::PHASE_PROSPERITY);
    expect("controversy: radicalism subsides afterward", after_rad < peak_rad / 2);
}

// 5. Exclusive participation conservation & population-weighted aggregation
static void test_exclusive_participation_conservation() {
    rota::core::World w;
    build_chain_world(w, 4, 400, 5);
    rc::CountryID c = add_empire(w, 4, 95'000, 7'500);
    // Heterogeneous populations to verify population-weighted national aggregation vs arithmetic mean
    w.location_economy.commoners[0] = 10'000;
    w.location_economy.commoners[1] = 10'000;
    w.location_economy.commoners[2] = 10'000;
    w.location_economy.commoners[3] = 200'000;
    w.country_state.legitimacy[c] = milli(350);

    bool conserved = true;
    for (int y = 0; y < 12; y++) {
        rota::time::TimeProgression::advance_years(w, 1);
        for (std::uint32_t loc = 0; loc < 4; loc++) {
            Fixed64 cs, es;
            for (std::uint8_t a = 0; a < rc::FACTION_AIM_COUNT; a++) {
                const Fixed64 c_sh = w.factions.commoner_support[loc][a];
                const Fixed64 e_sh = w.factions.elite_support[loc][a];
                if (c_sh < Fixed64() || e_sh < Fixed64()) conserved = false;
                cs += c_sh;
                es += e_sh;
            }
            if (cs > Fixed64(1) || es > Fixed64(1)) conserved = false;
        }
    }

    // Check population-weighted mean matches CountrySummary exactly
    const auto summaries = rota::queries::build_country_summaries(w);
    std::int64_t total_c = 0;
    Fixed64 weighted_land;
    for (std::uint32_t loc = 0; loc < 4; loc++) {
        total_c += w.location_economy.commoners[loc];
        weighted_land += w.factions.commoner_support[loc][rc::AIM_LAND_REFORM] * static_cast<std::int64_t>(w.location_economy.commoners[loc]);
    }
    const Fixed64 expected_land = weighted_land / total_c;
    const Fixed64 got_land = summaries[c].factions[rc::AIM_LAND_REFORM].commoner_support;

    expect("exclusive: shares non-negative and sum <= 1", conserved);
    expect("exclusive: national support is pop-weighted",
        std::abs((got_land - expected_land).raw_value()) <= 10);
}

// 6. Fulfilled demand resolves faction cleanly while other factions persist
static void test_fulfilled_demand() {
    rota::core::World w;
    build_chain_world(w, 6, 300, 6);
    rc::CountryID c = add_empire(w, 6, 100'000, 7'500);
    rota::time::TimeProgression::advance_years(w, 8);
    expect("fulfilled: Land Reform active before concession", w.factions.country_factions[c][rc::AIM_LAND_REFORM].active != 0);

    // Enact Land Reform twice via command until fulfilled (>= 0.85)
    bool ok1 = rota::core::Command::execute_command(w, 0, rota::core::Command::CMD_CONCEDE_FACTION,
        {{"country_id", static_cast<int>(c)}, {"aim", rc::AIM_LAND_REFORM}});
    bool ok2 = rota::core::Command::execute_command(w, 0, rota::core::Command::CMD_CONCEDE_FACTION,
        {{"country_id", static_cast<int>(c)}, {"aim", rc::AIM_LAND_REFORM}});
    expect("fulfilled: commands succeeded", ok1 && ok2);
    expect("fulfilled: aim no longer eligible", !rc::aim_eligible(w, c, rc::AIM_LAND_REFORM));

    rota::time::TimeProgression::advance_years(w, 2);
    expect("fulfilled: Land Reform dissolved", w.factions.country_factions[c][rc::AIM_LAND_REFORM].active == 0);
    expect("fulfilled: Expand Elite Positions persists", w.factions.country_factions[c][rc::AIM_EXPAND_ELITE_POSITIONS].active != 0);
}

// 7 & 8. Tiny radical faction vs powerful moderate faction
static void test_tiny_radical_and_powerful_moderate() {
    // 7. Tiny radical faction: 0.5% support, 95% radicalism -> minimal violence, no Security collapse, no rebellion
    {
        rota::core::World w;
        build_chain_world(w, 6, 300, 7);
        rc::CountryID c = add_empire(w, 6, 55'000, 2'000);
        w.country_state.legitimacy[c] = milli(400);
        w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].active = 1;
        w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism = milli(950);
        for (std::uint32_t loc = 0; loc < 6; loc++) {
            w.factions.commoner_support[loc][rc::AIM_CHANGE_REGIME] = milli(5);
            w.factions.elite_support[loc][rc::AIM_CHANGE_REGIME] = milli(5);
        }

        // Run one faction pass directly with controlled inputs
        std::vector<Fixed64> wage(6, milli(700));
        std::vector<Fixed64> ctrl = rc::compute_control(w);
        rc::FactionYearInput fin{ wage, ctrl, {6}, {6 * 55'000}, {6 * 2'000}, {milli(300)}, {Fixed64(1)}, {milli(700)}, {Fixed64()}, {milli(200)}, {Fixed64()} };
        // Keep grievance small so support stays tiny
        const auto out = rc::run_factions(w, fin);
        expect("tiny_radical: local violence stays tiny (<0.05)", out.violence_sum[c] / (6 * 55'000) < milli(50));
        expect("tiny_radical: does not ignite civil war", out.civil_war_new[c] == 0);
    }

    // 8. Powerful moderate faction: large support, low radicalism -> high influence, zero violence
    {
        rota::core::World w;
        build_chain_world(w, 6, 300, 8);
        rc::CountryID c = add_empire(w, 6, 55'000, 2'500);
        w.country_state.legitimacy[c] = milli(950);
        for (std::uint32_t loc = 0; loc < 6; loc++) {
            w.factions.elite_support[loc][rc::AIM_EXPAND_ELITE_POSITIONS] = milli(650);
            w.factions.commoner_support[loc][rc::AIM_EXPAND_ELITE_POSITIONS] = milli(250);
        }
        w.factions.country_factions[c][rc::AIM_EXPAND_ELITE_POSITIONS].active = 1;
        w.factions.country_factions[c][rc::AIM_EXPAND_ELITE_POSITIONS].radicalism = milli(100);

        std::vector<Fixed64> wage(6, milli(750));
        std::vector<Fixed64> ctrl = rc::compute_control(w);
        rc::FactionYearInput fin{ wage, ctrl, {6}, {6 * 55'000}, {6 * 2'500}, {milli(300)}, {Fixed64(1)}, {milli(750)}, {Fixed64()}, {milli(800)}, {Fixed64()} };
        const auto out = rc::run_factions(w, fin);
        const auto& rec = out.records[c][rc::AIM_EXPAND_ELITE_POSITIONS];
        expect("powerful_moderate: high political influence (>0.40)", rec.political_influence > milli(400));
        expect("powerful_moderate: stays Advocacy", rec.activity == rc::ACTIVITY_ADVOCACY);
        expect("powerful_moderate: zero violence", out.violence_sum[c] == Fixed64());
    }
}

// 9. Resilient vs fragile state: high Resilience blocks/delays rebellion without eliminating violence
static void test_resilient_vs_fragile() {
    auto run_rebellion_trials = [](Fixed64 resilience_val) {
        int rebellions = 0;
        for (std::uint64_t seed = 1; seed <= 120; seed++) {
            rota::core::World w;
            build_chain_world(w, 6, 400, seed);
            rc::CountryID c = add_empire(w, 6, 90'000, 7'000);
            w.country_state.legitimacy[c] = milli(100);
            for (std::uint32_t loc = 0; loc < 6; loc++) {
                w.factions.elite_support[loc][rc::AIM_CHANGE_REGIME] = milli(650);
                w.factions.commoner_support[loc][rc::AIM_CHANGE_REGIME] = milli(550);
                w.location_secular_cycle.commoner_satisfaction[loc] = milli(100);
                w.location_secular_cycle.elite_satisfaction[loc] = milli(50);
            }
            w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].active = 1;
            w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism = milli(880);

            std::vector<Fixed64> wage(6, milli(320));
            std::vector<Fixed64> ctrl = rc::compute_control(w);
            rc::FactionYearInput fin{ wage, ctrl, {6}, {6 * 90'000}, {6 * 7'000}, {milli(50)}, {milli(2400)}, {milli(320)}, {Fixed64()}, {resilience_val}, {Fixed64()} };
            const auto out = rc::run_factions(w, fin);
            if (out.civil_war_new[c] || out.coup_new[c]) rebellions++;
        }
        return rebellions;
    };

    const int fragile_rebs = run_rebellion_trials(milli(100));
    const int resilient_rebs = run_rebellion_trials(milli(900));
    expect("resilient_vs_fragile: fragile state rebels", fragile_rebs >= 5);
    expect("resilient_vs_fragile: resilient state blocks rebellion", resilient_rebs == 0);
}

// 10. Geographic concentration: concentrated local support damages local Security, leaves quiet regions untouched
static void test_geographic_concentration() {
    rota::core::World w;
    build_chain_world(w, 10, 400, 10);
    rc::CountryID c = add_empire(w, 10, 80'000, 4'000);
    w.country_state.legitimacy[c] = milli(200);
    w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].active = 1;
    w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism = milli(850);
    // Concentrate support ONLY in locations 8 and 9; locations 0..7 have zero support
    for (std::uint32_t loc = 0; loc < 10; loc++) {
        w.location_secular_cycle.commoner_satisfaction[loc] = (loc >= 8) ? milli(100) : Fixed64(1);
        w.location_secular_cycle.elite_satisfaction[loc] = (loc >= 8) ? milli(100) : Fixed64(1);
        if (loc >= 8) {
            w.factions.elite_support[loc][rc::AIM_CHANGE_REGIME] = milli(800);
            w.factions.commoner_support[loc][rc::AIM_CHANGE_REGIME] = milli(700);
        }
    }

    std::vector<Fixed64> wage(10, milli(650));
    std::vector<Fixed64> ctrl = rc::compute_control(w);
    rc::FactionYearInput fin{ wage, ctrl, {10}, {10 * 80'000}, {10 * 4'000}, {milli(100)}, {Fixed64(1)}, {milli(650)}, {Fixed64()}, {milli(800)}, {Fixed64()} };
    rc::run_factions(w, fin);

    expect("geo_concentration: concentrated loc has high violence", w.location_secular_cycle.local_violence[9] > milli(200));
    expect("geo_concentration: uninvolved core has negligible violence", w.location_secular_cycle.local_violence[1] < milli(30));
    expect("geo_concentration: exhaustion builds locally not uniformly",
        w.factions.commoner_exhaustion[9] > w.factions.commoner_exhaustion[1] * 4);
}

// 11. Exhaustion waves, persistence across faction dissolution, and uneven regional exposure
static void test_exhaustion_waves_and_persistence() {
    rota::core::World w;
    build_chain_world(w, 6, 400, 11);
    rc::CountryID c = add_empire(w, 6, 95'000, 7'500);
    w.country_state.legitimacy[c] = milli(100);
    for (std::uint32_t loc = 0; loc < 6; loc++) {
        w.location_secular_cycle.commoner_satisfaction[loc] = milli(150);
        w.location_secular_cycle.elite_satisfaction[loc] = milli(50);
    }

    // Run across two full sawtooth cycles under unresolved structural crisis
    bool saw_wave1 = false;
    bool saw_switch_on = false;
    int max_calm_run = 0;
    int cur_calm_run = 0;
    bool saw_wave2 = false;
    Fixed64 min_trough_re(1);
    for (int y = 0; y < 65; y++) {
        for (std::uint32_t loc = 0; loc < 6; loc++) {
            w.location_secular_cycle.commoner_satisfaction[loc] = milli(150);
            w.location_secular_cycle.elite_satisfaction[loc] = milli(50);
        }
        w.country_state.legitimacy[c] = milli(100);
        w.country_state.rebellion_cooldown[c] = 10; // isolate violence->exhaustion sawtooth without civil war

        std::vector<Fixed64> wage(6, milli(350));
        std::vector<Fixed64> ctrl = rc::compute_control(w);
        rc::FactionYearInput fin{ wage, ctrl, {6}, {6 * 95'000}, {6 * 7'500}, {Fixed64()}, {milli(2500)}, {milli(350)}, {Fixed64()}, {milli(50)}, {Fixed64()} };
        const auto out = rc::run_factions(w, fin);
        const Fixed64 vio = out.violence_sum[c] / (6 * 95'000);
        const Fixed64 re = out.effective_radicalism_sum[c] / (6 * 95'000);
        if (!saw_wave1 && vio > milli(450)) saw_wave1 = true;
        if (saw_wave1 && w.factions.commoner_exhausted[0]) saw_switch_on = true;
        if (saw_switch_on && !saw_wave2) {
            if (vio == Fixed64()) {
                cur_calm_run++;
                if (cur_calm_run > max_calm_run) max_calm_run = cur_calm_run;
                if (re < min_trough_re) min_trough_re = re;
            } else if (max_calm_run >= 10 && vio > milli(400)) {
                saw_wave2 = true;
            } else {
                cur_calm_run = 0;
            }
        }
    }
    expect("exhaustion: wave 1 erupts strongly (vio > 0.45)", saw_wave1);
    expect("exhaustion: switch activates after sustained violence", saw_switch_on);
    expect("exhaustion: deep calm trough (>=15y vio=0, Re<0.25)", max_calm_run >= 15 && min_trough_re < milli(250));
    expect("exhaustion: wave 2 re-erupts after trauma clears", saw_wave2);

    // Exhaustion and switch state persist even if faction dissolves or location changes owner
    w.factions.commoner_exhaustion[4] = milli(820);
    w.factions.commoner_exhausted[4] = 1;
    const Fixed64 exh_before = w.factions.commoner_exhaustion[4];
    w.factions.country_factions[c][rc::AIM_EXPAND_ELITE_POSITIONS].active = 0;
    rc::CountryID c2 = rc::create_country(w, "Successor", 0x33AA33, w.calendar.get_year());
    rc::set_location_owner(w, 4, c2);
    expect("exhaustion: persists across faction/owner change",
        w.factions.commoner_exhaustion[4] == exh_before && w.factions.commoner_exhausted[4] == 1);
}

// 12. Coalition & territorial selection: loyal stronghold resists, low-Control uninvolved stays loyal, no border permanence
static void test_coalition_and_territory() {
    rota::core::World w;
    build_chain_world(w, 8, 800, 12); // long chain: loc 0 control=1.0, loc 7 very low control
    rc::CountryID c = add_empire(w, 8, 80'000, 4'000);
    const std::vector<Fixed64> ctrl = rc::compute_control(w);
    const std::vector<Fixed64> res(w.countries.alive.size(), milli(200));

    // Activate coalition of Expand Elite Positions + Land Reform
    w.country_state.crises[c][rc::CRISIS_CIVIL_WAR].active = 1;
    w.country_state.crises[c][rc::CRISIS_CIVIL_WAR].duration = 10;
    w.country_state.crises[c][rc::CRISIS_CIVIL_WAR].intensity = milli(800);
    w.country_state.rebel_coalition_mask[c] = (1U << rc::AIM_EXPAND_ELITE_POSITIONS) | (1U << rc::AIM_LAND_REFORM);

    // Loc 1: high control (~0.73), modest sympathy -> loyal stronghold
    w.factions.elite_support[1][rc::AIM_EXPAND_ELITE_POSITIONS] = milli(250);
    // Loc 3, 4, 5: strong coalition support -> core rebels (loc 4 is behind front so it cannot flip on turn 1)
    for (std::uint32_t loc : {3U, 4U, 5U}) {
        w.factions.elite_support[loc][rc::AIM_EXPAND_ELITE_POSITIONS] = milli(700);
        w.factions.commoner_support[loc][rc::AIM_LAND_REFORM] = milli(600);
    }
    // Loc 7: VERY low control (~0.04) but ZERO coalition support -> MUST NOT revolt!

    rc::run_civil_wars(w, ctrl, res);
    const auto rebels = rc::rebel_sides(w);
    const rc::CountryID r = rebels[c];
    expect("territory: rebel side created", r != rc::INVALID_COUNTRY_ID);
    expect("territory: capital stays loyal", w.location_politics.occupier[0] == rc::INVALID_COUNTRY_ID);
    expect("territory: high-control stronghold resists", w.location_politics.occupier[1] == rc::INVALID_COUNTRY_ID);
    expect("territory: supportive core province revolts", w.location_politics.occupier[4] == r);
    expect("territory: low-control uninvolved loc does NOT join",
        w.location_politics.occupier[7] == rc::INVALID_COUNTRY_ID);
    expect("territory: owner_country unchanged (occupation only)",
        w.location_politics.owner_country[4] == c);
}

// 13. Capital coup: decisive capital-elite opposition triggers Coup instead of civil war
static void test_capital_coup() {
    int coups = 0;
    for (std::uint64_t seed = 1; seed <= 60; seed++) {
        rota::core::World w;
        build_chain_world(w, 6, 300, seed);
        rc::CountryID c = add_empire(w, 6, 85'000, 6'500);
        w.country_state.legitimacy[c] = milli(100);
        for (std::uint32_t loc = 0; loc < 6; loc++) {
            w.location_secular_cycle.elite_satisfaction[loc] = milli(50);
            w.location_secular_cycle.commoner_satisfaction[loc] = milli(200);
            w.factions.elite_support[loc][rc::AIM_CHANGE_REGIME] = milli(780);
            w.factions.commoner_support[loc][rc::AIM_CHANGE_REGIME] = milli(400);
        }
        w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].active = 1;
        w.factions.country_factions[c][rc::AIM_CHANGE_REGIME].radicalism = milli(880);

        std::vector<Fixed64> wage(6, milli(320));
        std::vector<Fixed64> ctrl = rc::compute_control(w);
        rc::FactionYearInput fin{ wage, ctrl, {6}, {6 * 85'000}, {6 * 6'500}, {Fixed64()}, {milli(2500)}, {milli(320)}, {Fixed64()}, {milli(50)}, {Fixed64()} };
        const auto out = rc::run_factions(w, fin);
        if (out.coup_new[c]) {
            coups++;
            expect("coup: applies elite cull", out.elite_keep[c] < Fixed64(1));
            expect("coup: sets CRISIS_COUP active", w.country_state.crises[c][rc::CRISIS_COUP].active != 0);
            break;
        }
    }
    expect("coup: decisive capital elite opposition can trigger coup", coups > 0);
}

// 14. Determinism: identical runs produce bit-identical state hashes
static void test_determinism() {
    auto run_once = []() {
        rota::core::World w;
        build_chain_world(w, 8, 500, 999);
        add_empire(w, 8, 70'000, 2'500);
        rota::time::TimeProgression::advance_years(w, 120);
        return rota::core::state_hash(w);
    };
    const std::uint64_t h1 = run_once();
    const std::uint64_t h2 = run_once();
    expect("determinism: identical state_hash over 120y", h1 == h2 && h1 != 0);
}

int main() {
    test_prosperous_body_politic();
    test_elite_competition();
    test_popular_immiseration();
    test_political_controversy();
    test_exclusive_participation_conservation();
    test_fulfilled_demand();
    test_tiny_radical_and_powerful_moderate();
    test_resilient_vs_fragile();
    test_geographic_concentration();
    test_exhaustion_waves_and_persistence();
    test_coalition_and_territory();
    test_capital_coup();
    test_determinism();

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
