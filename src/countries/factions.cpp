#include "countries/factions.h"

#include "core/hash.h"
#include "core/rng.h"
#include "core/world.h"
#include "economy/secular_cycle_system.h"

#include <algorithm>
#include <cstdint>

namespace rota::countries {

namespace {

using rota::map::LocationID;

const Fixed64 ZERO;
const Fixed64 ONE(1);

// Support formation & exclusive competition
const Fixed64 BASE_UNALIGNED = milli(850);         // contentment pull keeping people unaligned
const Fixed64 UNALIGNED_SAT_FLOOR = milli(300);    // minimum unaligned pull when wholly dissatisfied
const Fixed64 SUPPORT_ADJUST = milli(250);         // yearly move toward target share
const Fixed64 SUPPORT_EXIT_ADJUST = milli(550);    // faster realignment once an aim is fulfilled
const Fixed64 MIN_COMMONER_SUPPORT = milli(30);    // constituency needed to form a faction
const Fixed64 MIN_ELITE_SUPPORT = milli(50);
const Fixed64 EXIT_COMMONER_SUPPORT = milli(15);   // hysteresis floor before dissolving
const Fixed64 EXIT_ELITE_SUPPORT = milli(25);

// Aim appeal tuning
const Fixed64 ELITE_POS_BASE = milli(120);         // baseline advocacy in stable competition
const Fixed64 ELITE_POS_FELT_FLOOR = milli(850);   // felt overproduction where elite demand starts rising
const Fixed64 ELITE_POS_FELT_SPAN = milli(1150);   // felt overproduction span to full appeal
const Fixed64 ELITE_POS_POLICY_CUT = milli(750);   // patronage boost reduces appeal
const Fixed64 ELITE_POS_LAND_REACTION = milli(250); // elites seek state jobs when land is reformed
const Fixed64 ELITE_POS_ELIGIBLE_CAP = milli(850);
const Fixed64 ELITE_POS_PRESSURE_BASE = milli(650); // elite appeal per unit of felt overproduction
const Fixed64 ELITE_POS_PRESSURE_DIS = milli(550);  // more of it the more dissatisfied the elites
const Fixed64 ELITE_POS_COMMONER_APPEAL = milli(25); // commoners barely care about elite positions

const Fixed64 LAND_REFORM_WAGE_TOP = milli(760);   // commoners begin wanting land reform below this relative wage
const Fixed64 LAND_REFORM_WAGE_SPAN = milli(500);
const Fixed64 LAND_REFORM_POLICY_CUT = milli(750);
const Fixed64 LAND_REFORM_ELIGIBLE_CAP = milli(850);
const Fixed64 LAND_REFORM_COUNTER_ELITE = milli(320); // locked-out counter-elites allying with commoners
const Fixed64 LAND_REFORM_ELITE_FELT_MIN = milli(1350);
const Fixed64 LAND_REFORM_BASE = milli(80);          // commoner appeal with no wage pressure
const Fixed64 LAND_REFORM_PRESSURE_BASE = milli(650);
const Fixed64 LAND_REFORM_PRESSURE_DIS = milli(550);
const Fixed64 CROSS_CLASS_GRIEVANCE_APPEAL = milli(300); // pull of an acute grievance on the class the aim doesn't serve

const Fixed64 REGIME_LEGIT_CEIL = milli(920);
const Fixed64 REGIME_ELITE_LEGIT = milli(850);
const Fixed64 REGIME_COMMONER_LEGIT = milli(500);
const Fixed64 REGIME_FRONTIER_PULL = milli(200);   // low-control provincial elites lean anti-regime
const Fixed64 REGIME_GRIEVANCE_APPEAL = milli(900);
const Fixed64 REGIME_FRONTIER_BASE = milli(250);
const Fixed64 REGIME_FRONTIER_LEGIT = milli(750);
const Fixed64 REGIME_ELITE_BASE = milli(400);
const Fixed64 REGIME_ELITE_DIS = milli(900);
const Fixed64 REGIME_COMMONER_BASE = milli(350);
const Fixed64 REGIME_COMMONER_DIS = milli(850);

// Faction radicalism & activity
const Fixed64 FACTION_RAD_RATE = milli(220);
const Fixed64 FACTION_RAD_FADE = milli(380);
const Fixed64 FACTION_RAD_TOLERANCE = milli(360);  // discontent below this stays in ordinary politics
const Fixed64 FACTION_RAD_LEGIT = milli(750);      // share of structural radicalism legitimacy holds back
const Fixed64 FACTION_GRIEVANCE_LEGIT = milli(250); // legitimacy only lightly dampens acute controversies
const Fixed64 FACTION_GRIEVANCE_DECAY = milli(80);
const Fixed64 FACTION_ELITE_CLASS_WEIGHT = milli(2000); // elites' weight inside a faction's discontent/exhaustion
const Fixed64 FACTION_AIM_GRIEVANCE = milli(300);  // extra radicalism from severe aim-specific hardship
const Fixed64 HARDSHIP_FELT_FLOOR = milli(1250);   // felt overproduction where elite-position hardship starts
const Fixed64 HARDSHIP_FELT_SPAN = milli(1500);
const Fixed64 HARDSHIP_WAGE_TOP = milli(480);      // mean wage below which land hardship starts
const Fixed64 HARDSHIP_WAGE_SPAN = milli(360);
const Fixed64 HARDSHIP_LEGIT_TOP = milli(550);     // legitimacy below which regime hardship starts, full at zero
const Fixed64 PROTEST_ON = milli(200);
const Fixed64 VIOLENCE_ON = milli(400);            // below this is advocacy and protest: zero Security penalty; above 1, no violence at all

// Local mobilization & violence mapping
const Fixed64 LOC_ELITE_WEIGHT = milli(800);       // local elite share's weight in active radicalism & violence
const Fixed64 LOC_COMMONER_WEIGHT = milli(350);    // local commoner share's weight
const Fixed64 VIOLENCE_SUPPRESS_SCALE = milli(850);

// Population-level conflict exhaustion (SRI-inspired hysteresis switch for ~34-38y ~50/50 sawtooth waves)
const Fixed64 EXHAUST_ON = milli(800);               // exhaustion level where conflict trauma activates suppression
const Fixed64 EXHAUST_OFF = milli(120);              // exhaustion level where trauma clears and a new wave can form
const Fixed64 EXHAUST_VIOLENCE_GAIN = milli(80);     // buildup per unit of local violence per year (~16-19y violent phase)
const Fixed64 EXHAUST_ELITE_MULT = milli(1100);      // elites bear political violence attrition directly
const Fixed64 EXHAUST_DECAY = milli(40);             // generational forgetting (~17-19y deep calm trough)
const Fixed64 EXHAUST_SUPPRESSION = milli(880);      // strong target radicalism suppression while switch is active
const Fixed64 EXHAUST_SWITCH_FLOOR = milli(720);     // minimum active suppression weight while switch stays ON
const Fixed64 EXHAUST_POSTWAR_PULSE = milli(240);    // post-war exhaustion added when a civil war ends
const Fixed64 EXHAUST_COUP_PULSE = milli(180);
const Fixed64 EXHAUST_COUP_COMMONER_PULSE = milli(50); // a palace coup barely touches the commoners

// Political strength, concessions & rebellions
const Fixed64 INFLUENCE_ELITE_W = milli(750);
const Fixed64 INFLUENCE_COMMONER_W = milli(250);
const Fixed64 POWER_ELITE_W = milli(700);
const Fixed64 POWER_COMMONER_W = milli(350);

const Fixed64 CONCESSION_INFLUENCE_MIN = milli(220);
const Fixed64 CONCESSION_RAD_MIN = milli(180);
const Fixed64 CONCESSION_CHANCE_SCALE = milli(300);
const Fixed64 CONCESSION_PATRONAGE_STEP = milli(450);
const Fixed64 CONCESSION_LAND_STEP = milli(450);
const Fixed64 CONCESSION_REGIME_LEGIT = milli(120);
const Fixed64 CONCESSION_RAD_KEEP = milli(400);
const Fixed64 VICTORY_RAD_KEEP = milli(550);       // a won rebellion's aim calms less than a conceded one
const Fixed64 DEFEAT_RAD_KEEP = milli(650);        // radicalism the losing coalition keeps
const Fixed64 CONCESSION_INFLUENCE_ALONE = milli(450); // influence that presses for a concession without radicalism
const Fixed64 CONCESSION_PATRONAGE_MAX = milli(750);
const Fixed64 CONCESSION_LAND_MAX = milli(750);
const Fixed64 CONCESSION_LAND_RAD = milli(300);
const Fixed64 CONCESSION_LAND_SUPPORT = milli(350);
const Fixed64 CONCESSION_REGIME_GRIEVANCE = milli(150);
const Fixed64 CONCESSION_REGIME_LEGIT_MIN = milli(350);
const Fixed64 CONCESSION_REGIME_RAD_MAX = milli(600);
const Fixed64 CONCESSION_PRESSURE_BASE = milli(300);
const Fixed64 CONCESSION_CHANCE_CAP = milli(500);

const Fixed64 REBELLION_RAD_MIN = milli(520);      // lead faction must be genuinely violent/radical
const Fixed64 COALITION_JOIN_RAD = milli(380);     // compatible factions near violence can join
const Fixed64 COALITION_JOIN_POWER = milli(50);
const Fixed64 REBELLION_RESILIENCE_SCALE = milli(620);
const Fixed64 REBELLION_MIN_POWER = milli(110);    // tiny radical factions cannot ignite nationwide rebellion
const Fixed64 REBELLION_BASE_HAZARD = milli(140);  // set to 0 to disable rebellions & coups
const Fixed64 REBELLION_HAZARD_CAP = milli(450);
const Fixed64 REBELLION_HAZARD_SPAN_MIN = milli(100); // keeps the hazard finite as the threshold nears 1

const Fixed64 COUP_CAPITAL_ELITE_MIN = milli(650); // decisive elite opposition in the capital
const Fixed64 COUP_ELITE_SAT_MAX = milli(250);
const Fixed64 COUP_LEGIT_MAX = milli(220);
const Fixed64 COUP_CHANCE = milli(220);            // share of eligible capital crises resolved as a palace coup vs civil war
const Fixed64 COUP_CULL = milli(20);
const Fixed64 COUP_LEGIT_SHOCK = milli(200);

const Fixed64 VICTORY_LEGIT_GAIN = milli(60);
const Fixed64 GOV_VICTORY_LEGIT_GAIN = milli(30);

const std::uint32_t CONCESSION_COOLDOWN_YEARS = 16;
const std::uint32_t COUP_COOLDOWN_YEARS = 14;
const std::uint32_t REBELLION_COOLDOWN_YEARS = 14;
const std::uint32_t CIVIL_WAR_MIN_YEARS = 8;
const std::uint32_t CIVIL_WAR_MAX_YEARS = 18;

Fixed64 clamp01(Fixed64 x) {
    return std::clamp(x, ZERO, ONE);
}

Fixed64 local_weight(Fixed64 commoner_share, Fixed64 elite_share) {
    return std::min(ONE, LOC_ELITE_WEIGHT * elite_share + LOC_COMMONER_WEIGHT * commoner_share);
}

FactionActivity classify_activity(Fixed64 radicalism) {
    if (radicalism >= VIOLENCE_ON) return ACTIVITY_VIOLENCE;
    if (radicalism >= PROTEST_ON) return ACTIVITY_PROTEST;
    return ACTIVITY_ADVOCACY;
}

void normalize_shares(std::array<Fixed64, FACTION_AIM_COUNT>& shares) {
    Fixed64 sum;
    for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
        shares[a] = std::max(ZERO, shares[a]);
        sum += shares[a];
    }
    if (sum > ONE) {
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            shares[a] = shares[a] / sum;
        }
    }
}

void apply_aim_effect(rota::core::World& w, CountryID c, FactionAim aim, bool from_victory) {
    auto& state = w.country_state;
    auto& f = w.factions.country_factions[c][aim];
    switch (aim) {
        case AIM_EXPAND_ELITE_POSITIONS:
            state.patronage_boost[c] = std::min(ONE, state.patronage_boost[c] + CONCESSION_PATRONAGE_STEP);
            break;
        case AIM_LAND_REFORM:
            state.land_reform_level[c] = std::min(ONE, state.land_reform_level[c] + CONCESSION_LAND_STEP);
            break;
        case AIM_CHANGE_REGIME:
            if (from_victory) {
                state.legitimacy[c] = std::min(ONE, state.legitimacy[c] + VICTORY_LEGIT_GAIN);
            } else {
                state.legitimacy[c] = std::min(ONE, state.legitimacy[c] + CONCESSION_REGIME_LEGIT);
            }
            break;
        default:
            break;
    }
    f.grievance = ZERO;
    f.radicalism = from_victory ? f.radicalism * VICTORY_RAD_KEEP : f.radicalism * CONCESSION_RAD_KEEP;
    f.years_active = 0;
    f.concession_cooldown = CONCESSION_COOLDOWN_YEARS;
}

} // namespace

void FactionStore::initialize_locations(std::uint32_t location_count) {
    for_each_location_field(*this, [location_count](auto& values, const auto& init) { values.assign(location_count, init); });
}

void FactionStore::reset_country(CountryID id) {
    if (id >= country_factions.size()) {
        country_factions.resize(static_cast<std::size_t>(id) + 1);
    }
    country_factions[id] = {};
}

void FactionStore::clear_location_support(LocationID loc) {
    commoner_support[loc] = {};
    elite_support[loc] = {};
}

void FactionStore::clear() {
    country_factions.clear();
    for_each_location_field(*this, [](auto& values, const auto&) { values.clear(); });
}

void FactionStore::feed_hash(rota::core::Hasher& h) const {
    h.feed(static_cast<std::uint32_t>(country_factions.size()));
    rota::core::feed_values(h, country_factions);
    h.feed(static_cast<std::uint32_t>(commoner_support.size()));
    for_each_location_field(*this, [&h](const auto& values, const auto&) { rota::core::feed_values(h, values); });
}

void feed_value(rota::core::Hasher& h, const FactionState& f) {
    h.feed(f.active);
    h.feed(f.activity);
    h.feed(f.in_rebellion);
    h.feed(f.radicalism.raw_value());
    h.feed(f.grievance.raw_value());
    h.feed(f.years_active);
    h.feed(f.concession_cooldown);
}

Fixed64 political_influence(Fixed64 elite_support, Fixed64 commoner_support) {
    return clamp01(INFLUENCE_ELITE_W * elite_support + INFLUENCE_COMMONER_W * commoner_support);
}

bool aims_compatible(FactionAim a, FactionAim b) {
    if (a == b) return true;
    // All three initial domestic aims can cooperate against an incumbent government;
    // future opposing aims (e.g. centralization vs independence) return false here.
    return a < FACTION_AIM_COUNT && b < FACTION_AIM_COUNT;
}

bool aim_eligible(const rota::core::World& w, CountryID c, FactionAim aim) {
    if (!w.countries.is_valid(c)) return false;
    const auto& state = w.country_state;
    const auto& f = w.factions.country_factions[c][aim];
    if (f.grievance > ZERO) return true;
    switch (aim) {
        case AIM_EXPAND_ELITE_POSITIONS:
            return state.patronage_boost[c] < ELITE_POS_ELIGIBLE_CAP;
        case AIM_LAND_REFORM:
            return state.land_reform_level[c] < LAND_REFORM_ELIGIBLE_CAP;
        case AIM_CHANGE_REGIME:
            return state.legitimacy[c] < REGIME_LEGIT_CEIL;
        default:
            return false;
    }
}

bool enact_faction_concession(rota::core::World& w, CountryID c, FactionAim aim) {
    if (!w.countries.is_valid(c) || aim >= FACTION_AIM_COUNT) return false;
    if (!aim_eligible(w, c, aim)) return false;
    apply_aim_effect(w, c, aim, false);
    w.render_dirty |= rota::core::DIRTY_ALL;
    return true;
}

bool inject_faction_grievance(rota::core::World& w, CountryID c, FactionAim aim, Fixed64 amount) {
    if (!w.countries.is_valid(c) || aim >= FACTION_AIM_COUNT) return false;
    auto& f = w.factions.country_factions[c][aim];
    f.grievance = clamp01(amount);
    if (f.grievance > ZERO && !f.active) {
        f.active = 1;
        f.activity = ACTIVITY_ADVOCACY;
    }
    w.render_dirty |= rota::core::DIRTY_ALL;
    return true;
}

void add_war_exhaustion(rota::core::World& w, LocationID loc, Fixed64 commoner_add, Fixed64 elite_add) {
    if (loc >= w.factions.commoner_exhaustion.size()) return;
    w.factions.commoner_exhaustion[loc] = clamp01(w.factions.commoner_exhaustion[loc] + commoner_add);
    w.factions.elite_exhaustion[loc] = clamp01(w.factions.elite_exhaustion[loc] + elite_add);
    if (w.factions.commoner_exhaustion[loc] >= EXHAUST_ON) w.factions.commoner_exhausted[loc] = 1;
    if (w.factions.elite_exhaustion[loc] >= EXHAUST_ON) w.factions.elite_exhausted[loc] = 1;
}

void apply_civil_war_aftermath(rota::core::World& w, CountryID c, bool rebel_won, bool gov_won) {
    if (!w.countries.is_valid(c)) return;
    auto& state = w.country_state;
    const std::uint32_t mask = state.rebel_coalition_mask[c];
    auto& facs = w.factions.country_factions[c];

    if (rebel_won) {
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            if (mask & (1U << a)) {
                apply_aim_effect(w, c, static_cast<FactionAim>(a), true);
            }
        }
        if (!(mask & (1U << AIM_CHANGE_REGIME))) {
            state.legitimacy[c] = std::min(ONE, state.legitimacy[c] + VICTORY_LEGIT_GAIN);
        }
    } else if (gov_won) {
        state.legitimacy[c] = std::min(ONE, state.legitimacy[c] + GOV_VICTORY_LEGIT_GAIN);
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            if (mask & (1U << a)) {
                facs[a].radicalism = facs[a].radicalism * DEFEAT_RAD_KEEP;
            }
        }
    }

    for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
        facs[a].in_rebellion = 0;
        if (facs[a].activity == ACTIVITY_REBELLION) {
            facs[a].activity = facs[a].active ? ACTIVITY_ADVOCACY : ACTIVITY_NONE;
        }
    }
    state.rebel_coalition_mask[c] = 0;
    state.rebellion_cooldown[c] = std::max(state.rebellion_cooldown[c], REBELLION_COOLDOWN_YEARS);

    const LocationID location_count = w.geography.location_count();
    for (LocationID loc = 0; loc < location_count; loc++) {
        if (w.location_politics.owner(loc) == c) {
            add_war_exhaustion(w, loc, EXHAUST_POSTWAR_PULSE, EXHAUST_POSTWAR_PULSE);
        }
    }
}

FactionYearOutput run_factions(rota::core::World& w, const FactionYearInput& in) {
    const CountryID slot_count = static_cast<CountryID>(w.countries.alive.size());
    const LocationID location_count = w.geography.location_count();
    const std::uint64_t year = w.calendar.get_year();

    auto& fs = w.factions;
    auto& state = w.country_state;
    auto& cyc = w.location_secular_cycle;
    const auto& eco = w.location_economy;

    FactionYearOutput out;
    out.effective_radicalism_sum.assign(slot_count, ZERO);
    out.violence_sum.assign(slot_count, ZERO);
    out.exhaustion_sum.assign(slot_count, ZERO);
    out.elite_keep.assign(slot_count, ONE);
    out.concessions.assign(slot_count, 0);
    out.coup_new.assign(slot_count, 0);
    out.civil_war_new.assign(slot_count, 0);
    out.records.assign(slot_count, {});

    struct AimAgg {
        Fixed64 commoner_supporters;
        Fixed64 elite_supporters;
        Fixed64 commoner_discontent;
        Fixed64 elite_discontent;
        Fixed64 commoner_exhaustion;
        Fixed64 elite_exhaustion;
        Fixed64 capital_elite_share;
    };
    std::vector<std::array<AimAgg, FACTION_AIM_COUNT>> agg(slot_count);

    // Pass 1: update local exclusive support shares toward aim appeals & aggregate nationally
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = w.location_politics.owner(loc);
        if (!w.countries.is_valid(c) || in.locations[c] <= 0) continue;

        const std::int64_t workers = std::max<std::int64_t>(eco.commoners[loc], 1);
        const std::int64_t elites = eco.elites[loc];
        const Fixed64 c_sat = cyc.commoner_satisfaction[loc];
        const Fixed64 e_sat = cyc.elite_satisfaction[loc];
        const Fixed64 c_dis = ONE - c_sat;
        const Fixed64 e_dis = ONE - e_sat;
        const Fixed64 local_pos = rota::economy::local_elite_positions(w, loc);
        const Fixed64 felt = elites / (local_pos + in.state_share[c] * in.control[loc] * elites);
        const Fixed64 wage = in.wage[loc];
        const Fixed64 legit = state.legitimacy[c];

        std::array<Fixed64, FACTION_AIM_COUNT> c_appeal{};
        std::array<Fixed64, FACTION_AIM_COUNT> e_appeal{};
        std::array<bool, FACTION_AIM_COUNT> eligible{};

        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            const FactionAim aim = static_cast<FactionAim>(a);
            eligible[a] = aim_eligible(w, c, aim);
            if (!eligible[a]) continue;
            const Fixed64 gr = fs.country_factions[c][a].grievance;

            switch (aim) {
                case AIM_EXPAND_ELITE_POSITIONS: {
                    const Fixed64 felt_pressure = clamp01((felt - ELITE_POS_FELT_FLOOR) / ELITE_POS_FELT_SPAN);
                    const Fixed64 policy_mult = ONE - ELITE_POS_POLICY_CUT * state.patronage_boost[c];
                    const Fixed64 land_react = ELITE_POS_LAND_REACTION * state.land_reform_level[c];
                    e_appeal[a] = (ELITE_POS_BASE + felt_pressure * (ELITE_POS_PRESSURE_BASE + ELITE_POS_PRESSURE_DIS * e_dis) + land_react) * policy_mult
                        + REGIME_GRIEVANCE_APPEAL * gr;
                    c_appeal[a] = ELITE_POS_COMMONER_APPEAL * felt_pressure * policy_mult + CROSS_CLASS_GRIEVANCE_APPEAL * gr;
                    break;
                }
                case AIM_LAND_REFORM: {
                    const Fixed64 wage_pressure = clamp01((LAND_REFORM_WAGE_TOP - wage) / LAND_REFORM_WAGE_SPAN);
                    const Fixed64 policy_mult = ONE - LAND_REFORM_POLICY_CUT * state.land_reform_level[c];
                    c_appeal[a] = (LAND_REFORM_BASE + wage_pressure * (LAND_REFORM_PRESSURE_BASE + LAND_REFORM_PRESSURE_DIS * c_dis)) * policy_mult
                        + REGIME_GRIEVANCE_APPEAL * gr;
                    const Fixed64 counter_elite = felt > LAND_REFORM_ELITE_FELT_MIN
                        ? clamp01((felt - LAND_REFORM_ELITE_FELT_MIN) / ONE) * e_dis * LAND_REFORM_COUNTER_ELITE
                        : ZERO;
                    e_appeal[a] = counter_elite * policy_mult + CROSS_CLASS_GRIEVANCE_APPEAL * gr;
                    break;
                }
                case AIM_CHANGE_REGIME: {
                    const Fixed64 low_legit = std::max(ZERO, REGIME_LEGIT_CEIL - legit);
                    const Fixed64 frontier = (ONE - in.control[loc]) * REGIME_FRONTIER_PULL * (REGIME_FRONTIER_BASE + REGIME_FRONTIER_LEGIT * low_legit);
                    e_appeal[a] = REGIME_ELITE_LEGIT * low_legit * (REGIME_ELITE_BASE + REGIME_ELITE_DIS * e_dis)
                        + frontier + REGIME_GRIEVANCE_APPEAL * gr;
                    c_appeal[a] = REGIME_COMMONER_LEGIT * low_legit * (REGIME_COMMONER_BASE + REGIME_COMMONER_DIS * c_dis)
                        + REGIME_GRIEVANCE_APPEAL * gr;
                    break;
                }
                default:
                    break;
            }
        }

        const Fixed64 c_unaligned = BASE_UNALIGNED * (UNALIGNED_SAT_FLOOR + (ONE - UNALIGNED_SAT_FLOOR) * c_sat);
        const Fixed64 e_unaligned = BASE_UNALIGNED * (UNALIGNED_SAT_FLOOR + (ONE - UNALIGNED_SAT_FLOOR) * e_sat);
        Fixed64 c_total = c_unaligned;
        Fixed64 e_total = e_unaligned;
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            c_total += c_appeal[a];
            e_total += e_appeal[a];
        }

        auto& c_sup = fs.commoner_support[loc];
        auto& e_sup = fs.elite_support[loc];
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            const Fixed64 c_target = eligible[a] ? c_appeal[a] / c_total : ZERO;
            const Fixed64 e_target = eligible[a] ? e_appeal[a] / e_total : ZERO;
            const Fixed64 rate = eligible[a] ? SUPPORT_ADJUST : SUPPORT_EXIT_ADJUST;
            c_sup[a] += rate * (c_target - c_sup[a]);
            e_sup[a] += rate * (e_target - e_sup[a]);
        }
        normalize_shares(c_sup);
        normalize_shares(e_sup);

        const Fixed64 active_c_exh = fs.commoner_exhausted[loc]
            ? EXHAUST_SWITCH_FLOOR + (ONE - EXHAUST_SWITCH_FLOOR) * fs.commoner_exhaustion[loc]
            : ZERO;
        const Fixed64 active_e_exh = fs.elite_exhausted[loc]
            ? EXHAUST_SWITCH_FLOOR + (ONE - EXHAUST_SWITCH_FLOOR) * fs.elite_exhaustion[loc]
            : ZERO;

        const bool is_cap = w.countries.capital[c] == loc;
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            const Fixed64 cs = c_sup[a] * workers;
            const Fixed64 es = e_sup[a] * elites;
            AimAgg& g = agg[c][a];
            g.commoner_supporters += cs;
            g.elite_supporters += es;
            g.commoner_discontent += cs * c_dis;
            g.elite_discontent += es * e_dis;
            g.commoner_exhaustion += cs * active_c_exh;
            g.elite_exhaustion += es * active_e_exh;
            if (is_cap) g.capital_elite_share = e_sup[a];
        }
    }

    // Pass 2: per-country faction lifecycle, radicalism, activity, AI concessions, coups & rebellions
    for (CountryID c = 0; c < slot_count; c++) {
        if (!w.countries.is_valid(c) || in.locations[c] <= 0) continue;

        auto& facs = fs.country_factions[c];
        const Fixed64 legit = state.legitimacy[c];
        const Fixed64 resilience = in.resilience[c];
        const bool at_war = state.crises[c][CRISIS_CIVIL_WAR].active != 0;

        // Clear last year's one-year coup indicator
        state.crises[c][CRISIS_COUP].active = 0;
        if (state.rebellion_cooldown[c] > 0) state.rebellion_cooldown[c] -= 1;

        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            const FactionAim aim = static_cast<FactionAim>(a);
            FactionState& f = facs[a];
            const AimAgg& g = agg[c][a];
            FactionRecord& rec = out.records[c][a];

            if (f.concession_cooldown > 0) f.concession_cooldown -= 1;

            const Fixed64 nat_c = g.commoner_supporters / in.workers[c];
            const Fixed64 nat_e = in.elites[c] > 0 ? g.elite_supporters / in.elites[c] : ZERO;
            const bool eligible = aim_eligible(w, c, aim);

            if (!f.active) {
                if (eligible && (nat_c >= MIN_COMMONER_SUPPORT || nat_e >= MIN_ELITE_SUPPORT || f.grievance > ZERO)) {
                    f.active = 1;
                    f.years_active = 0;
                }
            } else if (!f.in_rebellion) {
                if (!eligible || (nat_c < EXIT_COMMONER_SUPPORT && nat_e < EXIT_ELITE_SUPPORT && f.grievance <= ZERO)) {
                    f.active = 0;
                    f.activity = ACTIVITY_NONE;
                    f.radicalism = ZERO;
                    f.years_active = 0;
                }
            }

            rec.active = f.active;
            rec.in_rebellion = f.in_rebellion;
            rec.commoner_support = nat_c;
            rec.elite_support = nat_e;
            rec.political_influence = political_influence(nat_e, nat_c);
            rec.revolutionary_power = clamp01(POWER_ELITE_W * nat_e + POWER_COMMONER_W * nat_c);

            if (!f.active) {
                f.grievance = std::max(ZERO, f.grievance - FACTION_GRIEVANCE_DECAY);
                continue;
            }

            f.years_active += 1;

            const Fixed64 sup_c_dis = g.commoner_supporters > ZERO ? g.commoner_discontent / g.commoner_supporters : ZERO;
            const Fixed64 sup_e_dis = g.elite_supporters > ZERO ? g.elite_discontent / g.elite_supporters : ZERO;
            const Fixed64 sup_c_exh = g.commoner_supporters > ZERO ? g.commoner_exhaustion / g.commoner_supporters : ZERO;
            const Fixed64 sup_e_exh = g.elite_supporters > ZERO ? g.elite_exhaustion / g.elite_supporters : ZERO;

            const Fixed64 w_e = nat_e * FACTION_ELITE_CLASS_WEIGHT;
            const Fixed64 w_c = nat_c;
            const Fixed64 w_sum = w_e + w_c;
            const Fixed64 fac_dis = w_sum > ZERO ? (w_e * sup_e_dis + w_c * sup_c_dis) / w_sum : ZERO;
            const Fixed64 fac_exh = w_sum > ZERO ? (w_e * sup_e_exh + w_c * sup_c_exh) / w_sum : ZERO;

            Fixed64 aim_hardship;
            switch (aim) {
                case AIM_EXPAND_ELITE_POSITIONS:
                    aim_hardship = clamp01((in.felt_overproduction[c] - HARDSHIP_FELT_FLOOR) / HARDSHIP_FELT_SPAN) * FACTION_AIM_GRIEVANCE;
                    break;
                case AIM_LAND_REFORM:
                    aim_hardship = clamp01((HARDSHIP_WAGE_TOP - in.mean_wage[c]) / HARDSHIP_WAGE_SPAN) * FACTION_AIM_GRIEVANCE;
                    break;
                case AIM_CHANGE_REGIME:
                    aim_hardship = clamp01((HARDSHIP_LEGIT_TOP - legit) / HARDSHIP_LEGIT_TOP) * FACTION_AIM_GRIEVANCE;
                    break;
                default:
                    break;
            }

            const Fixed64 structural_raw = clamp01((fac_dis + aim_hardship - FACTION_RAD_TOLERANCE) / (ONE - FACTION_RAD_TOLERANCE))
                * (ONE - FACTION_RAD_LEGIT * legit);
            const Fixed64 issue_raw = f.grievance * (ONE - FACTION_GRIEVANCE_LEGIT * legit);
            const Fixed64 raw_target = clamp01(structural_raw + issue_raw);
            const Fixed64 exh_mult = ONE - EXHAUST_SUPPRESSION * fac_exh;
            const Fixed64 rad_target = clamp01(raw_target * exh_mult);

            const Fixed64 rate = rad_target < f.radicalism ? FACTION_RAD_FADE : FACTION_RAD_RATE;
            f.radicalism = clamp01(f.radicalism + rate * (rad_target - f.radicalism));
            f.grievance = std::max(ZERO, f.grievance - FACTION_GRIEVANCE_DECAY);

            f.activity = f.in_rebellion && at_war ? ACTIVITY_REBELLION : classify_activity(f.radicalism);

            rec.activity = f.activity;
            rec.radicalism = f.radicalism;
            rec.radicalism_target = rad_target;
            rec.exhaustion = fac_exh;
        }

        // Minimal AI government response: consider conceding to the strongest pressuring faction
        if (!at_war) {
            std::uint8_t best_aim = FACTION_AIM_COUNT;
            Fixed64 best_pressure;
            for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
                const FactionState& f = facs[a];
                const FactionRecord& rec = out.records[c][a];
                if (!f.active || f.concession_cooldown > 0) continue;
                if (rec.political_influence < CONCESSION_INFLUENCE_MIN) continue;
                if (f.radicalism < CONCESSION_RAD_MIN && rec.political_influence < CONCESSION_INFLUENCE_ALONE) continue;

                // Feasibility guards for each demand
                bool feasible = false;
                switch (static_cast<FactionAim>(a)) {
                    case AIM_EXPAND_ELITE_POSITIONS:
                        feasible = state.patronage_boost[c] < CONCESSION_PATRONAGE_MAX && in.army_shortfall[c] <= ZERO && state.treasury[c] > ZERO;
                        break;
                    case AIM_LAND_REFORM:
                        feasible = state.land_reform_level[c] < CONCESSION_LAND_MAX && (f.radicalism >= CONCESSION_LAND_RAD || rec.commoner_support >= CONCESSION_LAND_SUPPORT);
                        break;
                    case AIM_CHANGE_REGIME:
                        feasible = f.grievance >= CONCESSION_REGIME_GRIEVANCE || (legit >= CONCESSION_REGIME_LEGIT_MIN && f.radicalism < CONCESSION_REGIME_RAD_MAX);
                        break;
                    default:
                        break;
                }
                if (!feasible) continue;

                const Fixed64 pressure = rec.political_influence * (CONCESSION_PRESSURE_BASE + f.radicalism);
                if (pressure > best_pressure) {
                    best_pressure = pressure;
                    best_aim = a;
                }
            }

            if (best_aim < FACTION_AIM_COUNT) {
                const Fixed64 chance = std::min(CONCESSION_CHANCE_CAP, CONCESSION_CHANCE_SCALE * best_pressure);
                if (rota::core::chance(chance, rota::core::keyed_hash(w.seed, year, rota::core::STREAM_CONCESSION, c))) {
                    apply_aim_effect(w, c, static_cast<FactionAim>(best_aim), false);
                    out.concessions[c] |= static_cast<std::uint8_t>(1U << best_aim);
                    // Refresh activity after concession
                    FactionState& f = facs[best_aim];
                    f.activity = classify_activity(f.radicalism);
                    out.records[c][best_aim].radicalism = f.radicalism;
                    out.records[c][best_aim].activity = f.activity;
                }
            }
        }

        // Rebellion & Coup escalation (replaces random CRISIS_CIVIL_WAR & CRISIS_COUP)
        if (!at_war && state.rebellion_cooldown[c] == 0 && REBELLION_BASE_HAZARD > ZERO) {
            std::uint8_t lead = FACTION_AIM_COUNT;
            Fixed64 lead_score;
            for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
                const FactionState& f = facs[a];
                if (!f.active || f.activity < ACTIVITY_VIOLENCE || f.radicalism < REBELLION_RAD_MIN) continue;
                const Fixed64 score = out.records[c][a].revolutionary_power * f.radicalism;
                if (score > lead_score) {
                    lead_score = score;
                    lead = a;
                }
            }

            if (lead < FACTION_AIM_COUNT) {
                std::uint32_t coalition_mask = 1U << lead;
                for (std::uint8_t b = 0; b < FACTION_AIM_COUNT; b++) {
                    if (b == lead || !facs[b].active) continue;
                    if (facs[b].radicalism < COALITION_JOIN_RAD) continue;
                    if (out.records[c][b].revolutionary_power < COALITION_JOIN_POWER) continue;
                    bool compat = true;
                    for (std::uint8_t m = 0; m < FACTION_AIM_COUNT; m++) {
                        if ((coalition_mask & (1U << m)) && !aims_compatible(static_cast<FactionAim>(m), static_cast<FactionAim>(b))) {
                            compat = false;
                            break;
                        }
                    }
                    if (compat) coalition_mask |= 1U << b;
                }

                // Exclusive participation guarantees summing coalition support never double-counts
                Fixed64 coal_c;
                Fixed64 coal_e;
                Fixed64 coal_rad_num;
                Fixed64 coal_power_sum;
                Fixed64 cap_elite_coal;
                for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
                    if (!(coalition_mask & (1U << a))) continue;
                    coal_c += out.records[c][a].commoner_support;
                    coal_e += out.records[c][a].elite_support;
                    const Fixed64 p = out.records[c][a].revolutionary_power;
                    coal_rad_num += p * facs[a].radicalism;
                    coal_power_sum += p;
                    cap_elite_coal += agg[c][a].capital_elite_share;
                }
                const Fixed64 coal_power = clamp01(POWER_ELITE_W * coal_e + POWER_COMMONER_W * coal_c);
                const Fixed64 coal_rad = coal_power_sum > ZERO ? coal_rad_num / coal_power_sum : ZERO;
                const Fixed64 threat = coal_power * coal_rad;
                const Fixed64 threshold = resilience * REBELLION_RESILIENCE_SCALE + REBELLION_MIN_POWER;

                if (threat > threshold) {
                    const Fixed64 denom = std::max(REBELLION_HAZARD_SPAN_MIN, ONE - threshold);
                    const Fixed64 p = std::min(REBELLION_HAZARD_CAP, REBELLION_BASE_HAZARD * (threat - threshold) / denom);
                    if (rota::core::chance(p, rota::core::keyed_hash(w.seed, year, rota::core::STREAM_REBELLION_ROLL, c))) {
                        const LocationID cap = w.countries.capital[c];
                        const bool elite_led_coalition = (coalition_mask & ((1U << AIM_CHANGE_REGIME) | (1U << AIM_EXPAND_ELITE_POSITIONS))) != 0;
                        const bool coup_eligible = cap != rota::map::INVALID_LOCATION_ID
                            && elite_led_coalition
                            && cap_elite_coal >= COUP_CAPITAL_ELITE_MIN
                            && cyc.elite_satisfaction[cap] <= COUP_ELITE_SAT_MAX
                            && legit <= COUP_LEGIT_MAX
                            && coal_rad > resilience;
                        const bool coup = coup_eligible
                            && rota::core::chance(COUP_CHANCE, rota::core::keyed_hash(w.seed, year, rota::core::STREAM_COUP_ROLL, c));

                        if (coup) {
                            Crisis& cr = state.crises[c][CRISIS_COUP];
                            cr.active = 1;
                            cr.age = 0;
                            cr.duration = 1;
                            cr.intensity = coal_rad;
                            out.coup_new[c] = 1;
                            out.elite_keep[c] = ONE - COUP_CULL * coal_rad;
                            state.legitimacy[c] = std::max(ZERO, state.legitimacy[c] - COUP_LEGIT_SHOCK * coal_rad);
                            for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
                                if ((coalition_mask & (1U << a)) && a != AIM_LAND_REFORM) {
                                    apply_aim_effect(w, c, static_cast<FactionAim>(a), false);
                                    out.records[c][a].radicalism = facs[a].radicalism;
                                }
                            }
                            add_war_exhaustion(w, cap, EXHAUST_COUP_COMMONER_PULSE, EXHAUST_COUP_PULSE);
                            state.rebellion_cooldown[c] = COUP_COOLDOWN_YEARS;
                        } else {
                            Crisis& cr = state.crises[c][CRISIS_CIVIL_WAR];
                            cr.active = 1;
                            cr.age = 0;
                            cr.intensity = coal_rad;
                            cr.duration = CIVIL_WAR_MIN_YEARS + static_cast<std::uint32_t>(
                                rota::core::keyed_hash(w.seed, year, rota::core::STREAM_REBELLION_DURATION, c)
                                % (CIVIL_WAR_MAX_YEARS - CIVIL_WAR_MIN_YEARS + 1));
                            state.rebel_coalition_mask[c] = coalition_mask;
                            out.civil_war_new[c] = 1;
                            for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
                                if (coalition_mask & (1U << a)) {
                                    facs[a].in_rebellion = 1;
                                    facs[a].activity = ACTIVITY_REBELLION;
                                    out.records[c][a].in_rebellion = 1;
                                    out.records[c][a].activity = ACTIVITY_REBELLION;
                                }
                            }
                        }
                    }
                }
            }
        } else if (at_war) {
            // Advance active civil war timer; stalemate ends it when duration is reached
            Crisis& cr = state.crises[c][CRISIS_CIVIL_WAR];
            cr.age += 1;
            if (cr.age >= cr.duration) {
                cr.active = 0;
            }
        }
    }

    // Pass 3: local active radicalism, local political violence & violence-driven exhaustion
    for (LocationID loc = 0; loc < location_count; loc++) {
        const CountryID c = w.location_politics.owner(loc);
        if (!w.countries.is_valid(c) || in.locations[c] <= 0) continue;

        const auto& facs = fs.country_factions[c];
        const auto& c_sup = fs.commoner_support[loc];
        const auto& e_sup = fs.elite_support[loc];

        Fixed64 raw_rad;
        Fixed64 raw_vio;
        for (std::uint8_t a = 0; a < FACTION_AIM_COUNT; a++) {
            const FactionState& f = facs[a];
            if (!f.active) continue;
            const Fixed64 lw = local_weight(c_sup[a], e_sup[a]);
            raw_rad += lw * f.radicalism;
            if (f.activity >= ACTIVITY_VIOLENCE && f.radicalism > VIOLENCE_ON) {
                const Fixed64 vio_intensity = (f.radicalism - VIOLENCE_ON) / (ONE - VIOLENCE_ON);
                raw_vio += lw * vio_intensity;
            }
        }

        const Fixed64 suppress = in.suppression_per_worker[c] * in.control[loc];
        cyc.effective_radicalism[loc] = clamp01(std::min(ONE, raw_rad) - suppress);
        cyc.local_violence[loc] = clamp01(std::min(ONE, raw_vio) - suppress * VIOLENCE_SUPPRESS_SCALE);

        // Exhaustion builds during active violence until crossing EXHAUST_ON (activating the switch),
        // then decays in calm until falling below EXHAUST_OFF (ending the generational lull).
        const Fixed64 vio = cyc.local_violence[loc];
        const auto step_exhaustion = [&](Fixed64& exh, std::uint8_t& active, Fixed64 gain) {
            if (active) {
                exh = clamp01(exh - EXHAUST_DECAY + gain * vio);
                if (exh <= EXHAUST_OFF) active = 0;
            } else {
                const Fixed64 decay = vio <= ZERO ? EXHAUST_DECAY : ZERO;
                exh = clamp01(exh - decay + gain * vio);
                if (exh >= EXHAUST_ON) active = 1;
            }
        };
        step_exhaustion(fs.commoner_exhaustion[loc], fs.commoner_exhausted[loc], EXHAUST_VIOLENCE_GAIN);
        step_exhaustion(fs.elite_exhaustion[loc], fs.elite_exhausted[loc], EXHAUST_VIOLENCE_GAIN * EXHAUST_ELITE_MULT);

        const std::int64_t workers = std::max<std::int64_t>(eco.commoners[loc], 1);
        out.effective_radicalism_sum[c] += cyc.effective_radicalism[loc] * workers;
        out.violence_sum[c] += vio * workers;
        out.exhaustion_sum[c] += fs.commoner_exhaustion[loc] * workers;
    }

    return out;
}

}
