# Rota Fortunae — Secular Cycles Specification

> The canonical reference for how secular cycles are meant to behave in Rota Fortunae: target
> trajectories, causal relationships, regime expectations, and verification standards. Synthesized
> from the dev's design threads and `Planning/` sessions; conflicts resolved as of 2026-12-09. The
> satisfaction and faction design briefs this work came from
> ([07](design-notes/07-satisfaction-radicalism-brief.md),
> [08](design-notes/08-factions-brief.md)) are folded in here; where they differ, this document wins.
>
> For engine architecture, determinism, and current implementation details, see
> [`DESIGN.md`](DESIGN.md). For implementation code, see
> [`secular_cycle_system.cpp`](../src/economy/secular_cycle_system.cpp),
> [`factions.cpp`](../src/countries/factions.cpp), and [`civil_war.cpp`](../src/countries/civil_war.cpp).

---

## 1. Non-negotiable principles

- **Emergent dynamics, never scripted phases.** Prosperity, Strain, and Fracture are read-outs
  painted over real conditions. Never redefine phase thresholds to hit a metric, and never add
  phase-triggered resets, forced bleeds, or hard catches to manufacture oscillation. Fix the update
  rule that produces the wrong trajectory.
- **Real stocks, not circular gauges.** Drive the simulation from underlying quantities (commoners,
  elites, wages, elite positions, satisfaction, faction radicalism, exhaustion, treasury,
  legitimacy, security, control), not derived 0–1 read-out gauges feeding back into themselves.
- **One unified model across eras and regimes.** Do not hardcode "agrarian = violent" and
  "industrial = peaceful." The same rules must generate violent agrarian crashes, peaceful or
  reformist industrial cycles (such as Gilded Age through 1930s US), Ibn-Khaldun elite-driven
  cycles, and expansion-prolonged cycles as parameters and conditions change.
- **Robustness over brittle calibration.** Changing vital rates, social mobility, elite
  reproduction, starting density, or capacity growth should shift phase lengths, amplitudes, and
  crash depth — not lock the simulation into a permanent static equilibrium.
- **Success makes the fall harder.** A larger, wealthier, or longer-expanding empire accumulates
  more elites and harder structural imbalances; when its crisis arrives, it should hit harder and
  last longer.
- **Politics without characters.** Factions are interests organized around concrete aims, not
  organizations: no leaders, parties, households, opinion networks, or faction resources
  (treasuries, organization points, influence stocks) unless testing shows a concrete need.
- **Not every crisis is a civil war, and no crisis is a resting state.** Not every faction rebels
  and not every Fracture becomes a civil war. Favorable conditions can prolong or soften a phase,
  and a long depression or intercycle with intermittent disorder and failed reconsolidation is
  legitimate. A static equilibrium at low Security is not an intercycle.

---

## 2. Target cycle shapes and regimes

Numbers here are **historical shape targets** (from Turchin's structural-demographic theory), not
hard quotas.

### 2.1 Period and phase balance

| Regime | Target period | Character |
|---|---|---|
| **Static monogamous agrarian state (baseline)** | **~150–250 years** (~150–170y baseline) | Population and elites drive the cycle together. Integrative half (Prosperity + Strain) roughly balances disintegrative half (Fracture): approximately ~35–40% Prosperity, ~20–25% Strain, ~35–45% Fracture (~60–80y Fracture). |
| **Expanding / growing state** (Roman Republic, Rurikid Russia, sustained productivity growth) | **~200–300+ years** | New land or economic capacity absorbs population and opens elite positions, prolonging Prosperity and Strain. Fast enough sustained growth can avert the cycle or clear elites while total population keeps growing. |
| **Ibn-Khaldun / elite-driven state** (polygynous or very high elite reproduction) | **~80–100 years** | High elite reproduction triggers overproduction and Fracture even while commoner wages and population remain healthy; violence is explicitly expected to do the clearing here. |
| **Peaceful / nonviolent cycle** (violence and crises off, or resilient modern state) | **~200+ years**, shallower | Longer and gentler, but must still reliably clear elite overproduction with zero stuck fractures. Violence accelerates recovery; it is never a prerequisite for exiting Fracture. |

### 2.2 Trajectory benchmarks

- **Population pressure & peak:** Rises strongly in Prosperity, slows through Strain, and **peaks
  late in Strain** (never early in Strain, and commoner satisfaction must not collapse in late
  Prosperity). Without a food/goods system, peaking near ~0.95–1.05× capacity is expected; once
  food exists, allow a **~1.15–1.20× Malthusian overshoot** broken by actual food shortfalls/famine.
- **Population decline in Fracture:** Falls **gradually** over the whole Fracture (~60–80 years),
  forming a rounded curve rather than a cliff. Typical agrarian drop is **~25–35% of peak
  (×0.65–0.75)**. A ~50% crash (×0.5) belongs only to Black-Death-scale pandemics or catastrophic
  outliers; never drop 25% in 25 years or 70%. In a growing economy, absolute population need not
  fall at all if capacity outgrows population.
- **Elite swing & clearing:** Elites typically swing **~3–4×** trough-to-peak in monogamous
  agrarian cycles (7–8× is extreme and should trigger extreme violence). Elites peak early in
  Fracture, persist through the depression, and **must clear below ~1.0–1.2× positions** before
  Fracture exits. No "shallow cycles" exiting at 1.5× overproduction.
- **Post-clearing stabilization:** Once elite overproduction clears (`elites ≲ positions`),
  violence and turmoil should subside quickly — **within ~5 years** — rather than burning on for
  decades.

---

## 3. Conceptual separation of variables

Never conflate these quantities or route unrelated effects through the wrong one:

| Concept | Scope | Meaning | Key boundary |
|---|---|---|---|
| **Satisfaction** | Per pop class, per location | Slow-moving view of society at large and where it is going | *Not* government approval, nor a reaction to a passing law or scandal. Carries demographic inertia. |
| **Faction Support** | Per pop class, per location (aggregated nationally) | Share actively prioritizing a concrete political aim | Distinct from radicalism: large peaceful factions and tiny radical factions coexist. A class's shares never sum past its population; national figures are population-weighted, never a mean of location percentages. |
| **Radicalism** | Persistent per faction (and national structural aggregate) | Willingness to act by extraordinary or disruptive means | Faster than Satisfaction; can spike on acute grievances even when Satisfaction is high. |
| **Conflict Exhaustion** | Persistent per pop class, per location | Memory of actual violence and war (not protest) | Suppresses active radicalization into calm lulls *without* healing Satisfaction or erasing demands. Survives faction turnover and ownership change. |
| **Security** | Per location | Physical safety to live, farm, invest, and trade | Damaged only by *actual disorder* (`Violence`, `Rebellion`, war), never by dissatisfaction or protest alone. Recovers independently once safety returns. |
| **Control** | Per location (derived from capital) | Effective administrative reach over terrain and sea | Halves roughly every ~1,750 km effective distance (~25% at ~3,500 km for pre-modern empires). Scales tax collection, policing reach, and access to state elite jobs. Distinct from Security. |
| **Legitimacy** | Per country | Recognition of the state's right to rule and elite cooperation | Moderates political escalation and gates rebellion. Does *not* heal Satisfaction and should *not* gate elite biological reproduction. |
| **Resilience** | Per country (derived) | Ability to withstand political pressure without rebellion or collapse | Gates escalation into rebellion/coup, without preventing advocacy, protest, or low-level violence. |
| **Political influence / revolutionary power** | Per faction (derived) | Weight in ordinary politics / ability to take up arms | Both derived from support, with elites weighing more; never separate stocks. Laws and institutions may change influence, but disenfranchised commoners can still revolt. |

---

## 4. Core causal dynamics

### 4.1 Population, fertility, and mortality

- **Satisfaction-driven fertility drop + demographic momentum is the universal backbone.** Births
  must be able to fall below deaths so a dissatisfied population shrinks via fertility even in a
  peaceful or high-security society.
  - **Equilibrium-capacity framing (the Gilded Age rule):** Dissatisfaction lowers the *equilibrium
    capacity where births = deaths*, not growth well below capacity. A dissatisfied population far
    below its land's limit still grows rapidly.
  - **Nonlinear response:** Mild dissatisfaction barely reduces fertility; severe dissatisfaction
    reduces it disproportionately.
  - **Demographic momentum (~20-year lag):** Fertility responds roughly a generation late (standing
    in for age structure), carrying growth past the point conditions sour and keeping births
    depressed for decades into recovery.
- **Agrarian mortality shocks sit on top of the fertility backbone.** Once food/goods and epidemics
  exist, actual food shortfalls (famine) and disease add mortality shocks during agrarian crises
  and sharply dent Satisfaction. Direct war deaths should be a secondary factor for commoners
  compared to fertility suppression, reduced productive capacity, and disease/famine.
- **Carrying capacity across eras:** Grounded in food and land in agrarian eras; in industrial eras
  it should eventually reflect relative standard of living compared to recent generations.

### 4.2 Economy, wages, and wealth

- **No GDP; wealth is never negative.** Wealth is surplus value generated by productive activity
  and distributed as a running flow (pops do not accumulate wealth; only country and civilization
  treasuries accumulate). Falling below subsistence is a *food shortage*, not negative wealth.
- **Relative wage is the central economic coupling:** commoner wealth per head divided by overall
  wealth per head. The underlying wage share is a labor-market function of workers vs. jobs (never
  directly dependent on elite headcount), falling past ~50% as labor approaches ~90% of capacity.
- **Ownership simplification:** All productive land is treated as elite-owned; commoners work for
  wages, elites collect surplus, and the state collects taxes.

### 4.3 Elites, social mobility, and the late-fracture squeeze

- **Overproduction comes from two pumps:** biological reproduction (peacetime survival premium,
  amplified by polygyny) and upward social mobility driven by cheap labor (`μ₀ · (w₀ - w)/w · N`),
  where low commoner wages enrich well-to-do commoners and lift them into the elite. `w₀` is the
  structural zero-mobility threshold (shifted by conspicuous consumption, not volatile raw elite
  income).
- **Elite positions** combine local economic positions and nationally competitive state positions
  (military + funded patronage), with access to state positions weighted by local Control.
- **Two clearing mechanisms:**
  1. **Downward mobility** once population falls and wages recover above `w₀`. The commoners'
     satisfied wage must sit above `w₀` so peaceful cycles do not stall at a zero-mobility fixed
     point.
  2. **Conflict attrition** during political violence and civil wars. Civil-war elite deaths hit
     **across the entire country** (mostly elites near the top, since armies draw from the whole
     realm), not only at the front line, and cut elites far more sharply than commoners.
- **Elite Satisfaction and fertility:**
  - Driven by **elite overproduction** (competition for positions) and **elite income/lifestyle
    squeeze** (falling surplus per elite, especially late in Fracture when rising commoner wages
    squeeze remaining elites).
  - Dissatisfied elites raise fewer heirs. **Legitimacy should not multiply elite biological
    reproduction** — legitimacy measures cooperation with the state, not whether surplus elites
    raise heirs or seek degrees.
  - Elite satisfaction must stay low until surplus elites are nearly cleared, then recover rapidly
    once overproduction ends.
- **Elites dominate political violence.** Elite dissatisfaction must move political violence far
  more strongly than commoner dissatisfaction. Late in Fracture, commoner wages have often
  recovered; the remaining violence is driven by the squeeze on excess elites (Turchin's elite
  squeeze), forcing them into conflict or demotion until overproduction clears.

### 4.4 Satisfaction and turmoil feedback

- **Asymmetry and stickiness:** Satisfaction falls faster than it recovers and is sticky to rise
  until conditions clear a meaningful threshold, preventing premature demographic rebound the moment
  wages begin ticking up.
- **Commoner Satisfaction inputs:** Popular immiseration (low relative wages, and later food
  shortfalls/famine) **plus societal turmoil/radicalization**. People genuinely grow dissatisfied
  living in a polarizing, radicalizing society — this vicious circle is an accepted, permanent part
  of the design, and is what carries the memory of an elite crisis into commoner fertility on the
  peaceful path.
  - At population peak, wage misery alone should leave commoners roughly half-content so population
    keeps climbing through Strain and turns down as turmoil arrives; high wages late in Fracture
    must not buy off turmoil while elites remain un-cleared.
  - Eventually this turmoil input should come from a population-weighted aggregate of faction
    radicalism rather than a standalone country placeholder, while ensuring calm exhaustion troughs
    do not falsely heal Satisfaction and restart population growth early. The aggregate weights
    each faction's radicalism by its supporters over the whole population, unaligned included;
    never the most radical faction, which would let a tiny extremist movement depress national
    fertility. Until such an aggregate is validated, the country's structural radicalism keeps this
    role. If replacing it breaks cycles, find the feedback that failed before retuning unrelated
    systems, and never quietly change what Satisfaction means.
- **Acute grievances vs. societal satisfaction:** A scandal, discriminatory law, or single-issue
  controversy should raise the relevant faction's Radicalism (allowing protest in a healthy,
  prosperous society) without causing lasting societal dissatisfaction or a secular crisis.

### 4.5 Factions, activity, and father-son violence waves

- **Active politics in all phases:** Factions are country-level interests organized around concrete
  aims (such as expanding elite positions, land reform, tax changes, laws, institutions, regime
  change, autonomy, or independence) — no individual characters, leaders, or party machinery. They
  exist and exert peaceful pressure even in Prosperity. A faction can gain support, sway decisions,
  radicalize, be satisfied, or dissolve without ever rebelling; existing is distinct from joining a
  rebel coalition.
- **Aims are generic types with a target.** `Enact Law` and `Enact Institution` are each one type
  whose target is the law or institution, not a faction class per policy. Every aim defines when
  it is eligible, why each class supports it, which grievances radicalize it, when it is
  fulfilled, and which aims it cannot combine with. Start from a small set (an elite demand, a
  commoner demand, a specific reform), never build a policy or diplomatic system only to add aims,
  and never duplicate a country/aim/target combination.
- **Support asks whether a class wants the aim,** from the conditions that make it attractive
  (wages, land, elite opportunities, taxes, existing laws, culture). General Satisfaction affects
  how engaged people are, not which aim they want. Support forms locally per class and aggregates
  by population; a regional or separatist demand draws only on the population it concerns.
  - Support persists and moves toward a target, so alignments have continuity, but inertia must
    never keep a fulfilled or ineligible demand alive.
  - Participation is exclusive, with an unaligned remainder: each person actively backs one cause
    at most, so coalitions add supporters without double-counting. Prosperous societies are mostly
    unaligned; crises raise participation. This is a provisional simplification (overlapping
    sympathy with exclusive commitment at rebellion is the alternative), not a settled requirement.
- **Faction radicalism** moves toward a target built from its own supporters' structural
  grievances (a commoner reform movement does not radicalize because the elites are unhappy),
  aim-specific grievances, and political circumstances. High Satisfaction keeps the structural
  part small, while an issue grievance can still drive protest. Legitimacy governs willingness to
  challenge the state and Resilience whether a challenge can become rebellion; never apply one
  suppressive factor twice through correlated values.
- **Activity spectrum:**
  - `Advocacy`: ordinary political pressure; no Security penalty.
  - `Protest`: demonstrations, strikes, civil disobedience; political pressure and modest fiscal
    friction, no severe Security collapse.
  - `Violence`: riots, clashes, banditry, low-level insurgency; damages local Security and causes
    elite attrition.
  - `Rebellion`: organized armed challenge (civil war, palace coup, secession).
  - Movements do not have to pass sequentially through every tier and can de-escalate without
    disappearing. Damage scales with **actual local participation**, not radicalism alone (a tiny
    extremist minority at 100% radicalism cannot wreck a country).
  - Rebellion also needs strength against the state's Resilience, so a resilient state can see
    protest and violence without rebellion. A popular movement without elite backing can revolt,
    but fights weaker and takes less territory.
- **Conflict exhaustion** is a population-level memory, per class and location, of actual violence
  and war; protest and advocacy do not build it. It decays over time, and a faction's effective
  exhaustion comes from its supporters, so it survives faction turnover and changes of owner. It
  is not a Satisfaction penalty: it lowers willingness to mobilize without healing Satisfaction or
  Security, removing demands, or ending an active war. It is a simplification inspired by SRI
  compartment models, not an implementation of one.
- **Father-son waves (sawtooth cycles):**
  - Target period of **~30–50 years**, split roughly **half violent, half calm** (2–4 waves across
    a full Fracture).
  - Driven by population-level conflict exhaustion (SRI-inspired hysteresis): violence builds
    exhaustion until a trauma threshold activates suppression, driving active violence to **near
    zero** in **deep sawtooth troughs** so Security recovers during the calm half; exhaustion then
    decays until renewed outbreaks erupt if structural pressures remain unresolved.
  - Calm troughs must *not* erase underlying Satisfaction, faction demands, or the state's latent
    policing burden — otherwise a fractured state refills its treasury and buys off excess elites
    prematurely.
  - The intended pattern, possible rather than scripted (a peaceful Fracture may never reach the
    conflict rows, and a long intercycle may repeat them without reconsolidating):

    | Period | Satisfaction | Active radicalism | Exhaustion |
    |---|---|---|---|
    | Late Strain | Falling | Rising | Low |
    | First conflict | Low | High | Rising |
    | Relative calm | Low | Lower | High |
    | Renewed disorder | Low | Rising | Falling |
    | Structural recovery | Rising | Falling | Variable |

- **Factions matter before they rebel.** Their strength pushes autonomous government decisions
  through existing country mechanics. Autonomous governments can concede to strong factions
  (patronage, land reform, regime change), producing real fiscal or distributional trade-offs, or
  decline and defer. Patronage only absorbs a declining share of excess elites out of available
  treasury and must never mask underlying structural overproduction.
  - A fulfilled demand stops being a grievance, but does not remove broader dissatisfaction or
    other factions; opposing constituencies react through ordinary factions. No negotiation
    simulator.
  - Later, Civilizational Will lets the civilization player sway a government's response or back a
    movement within the intervention rules. A faction is never the player's to command, and backing
    a successor over a failing empire is a legitimate strategy.

### 4.6 The state: treasury, legitimacy, suppression, and collapse

- **State capacity splits into Treasury and Legitimacy** (not a single arbitrary gauge).
- **State collapse is an amplifier, not a prerequisite.** Pre-industrial agrarian states should
  commonly suffer fiscal collapse and civil wars, intensifying Fracture, but a fully solvent and
  functional state (like the US from 1870–1930) must still cycle through Strain and Fracture
  without collapsing.
- **Suppression and the "gunpowder mine":**
  - Suppression acts **per capita**, scales with local Control and Legitimacy, and only suppresses
    *disorder/violence* — never Satisfaction or structural overproduction.
  - Suppression should grow increasingly costly under heavy mobilization (ideally superlinearly),
    and the state pays to sit on latent mobilization potential so holding down a bloated elite
    drains the treasury before violence erupts.
  - An exceptionally wealthy or coercive state *can* hold down overt violence for a time — sitting
    atop a brittle "gunpowder mine" that shatters on an external shock (invasion, bankruptcy,
    succession crisis) — while its underlying demographic/peaceful cycle still operates unless
    sustained economic growth or reform relieves it.
- **Legitimacy behavior:** Erodes under unpaid obligations (especially army arrears), insecurity,
  severe radicalism, and divided/overproduced elites; rebuilds in calm times, successful wars, and
  elite underproduction. It should normally not pin at zero without an acute shock, cannot recover
  while elites remain deeply dissatisfied, and rebounds cleanly once overproduction clears.

### 4.7 Civil wars, coups, and breakaways

- **Coalitions and escalation:** Compatible violent factions combine into a rebel coalition
  (conserving exclusive supporter counts) once revolutionary power overcomes state Resilience.
  Compatibility is checked across the whole coalition with simple, explicit incompatibilities
  (centralizing a subject versus that subject's independence), and being compatible does not
  oblige a faction to join. The coalition carries its factions' demands; after a victory, unmet
  promises play out through ordinary factions. Decisive elite opposition in a collapsing capital
  can trigger a palace coup instead of a full civil war.
- **Geography of revolt:** Territory rebels from real local support, Control, and adjacency —
  never an arbitrary fixed share of the country, and low Control alone never makes an unsupportive
  location join a rebellion. A sympathetic location that fails to revolt stays loyal but can see
  protest or violence.
- **Institutional defection:** An administrative region (a vassal counted as owned territory, per
  [`WARFARE.md`](WARFARE.md)) aligns with a faction mainly through elite support in its seat, as
  its autonomy, Control and status allow, and can carry its whole territory into a rebellion even
  where its people don't back it. Decentralizing makes a large empire governable and creates the
  units that can defect or leave when the center weakens. Withholding cooperation (neutrality) is a
  later extension.
- **Secession and collapse:** A secessionist faction seeks to leave rather than to replace the
  government, and weak authority can let it go peacefully. A collapsing regional administration can
  become autonomous or sovereign without a conventional civil war.
- **Rebel armies:** Distinguish existing forces that defect from forces the rebels raise; popular
  support does not bring an equal share of the state's army. How wars are fought is
  [`WARFARE.md`](WARFARE.md)'s.
- **Multiple wars per Fracture:** Civil wars should leave room for multiple outbreaks inside one
  Fracture. A decisive civil war that clears or replaces the elite can legitimately end Fracture,
  while stalemates on low-Control frontiers should eventually produce **breakaways/secession** so
  empire fragmentation is visible on the map.

---

## 5. Verification and robustness expectations

Whenever tuning or changing cycle, faction, or war rules, verify with `tools/cycle_harness/cycle.py`
(and the Godot playtest runner for determinism and hash parity):

1. **Always check multiple seeds and country sizes** — both small high-control states and sprawling
   low-control empires.
2. **Always run three modes:** default (crises/rebellions on), rebellions/crises off, and the
   **peaceful path** (no crises and violence disabled). Every mode must clear elites below ~1.2×
   with zero stuck fractures.
3. **Read the flows before editing a rule** (births/deaths, elite births/promotions/demotions/war
   deaths, satisfaction vs. target, radicalism vs. target, exhaustion waves).
4. **Check robustness regimes when changing core dynamics:**
   - Vital-rate variation (fertility/mortality) and starting population density.
   - Elite reproduction (including an **Ibn-Khaldun** high-reproduction case) and slow downward
     mobility.
   - Sustained capacity/economic growth (~0.5%/yr should lengthen the cycle and let elites clear
     while population grows; ~1%/yr+ should avert the cycle).
   - Acute non-structural grievance in a healthy society (protest without lasting Satisfaction
     collapse).
   - Rapid Security recovery after conflict (demographic suppression persists while Satisfaction is
     low).
5. **Known structural boundary conditions (not bugs):**
   - **Too little net population growth** relative to carrying-capacity growth stalls in permanent
     Prosperity (deferred idea: a "cultural optimism" baby boom during prolonged Prosperity).
   - **Ahistorically cheap, high-reach suppression** can suppress overt violence until an external
     shock disrupts it.

### 5.1 What to measure

Peak radicalism and minimum Security say little. Measure instead: how low population pressure gets
in Fracture; how long net elite growth stays negative; whether the elite-position deficit closes
before population pressure rebounds; the lags from wage recovery to Satisfaction recovery and from
there to renewed growth; whether demographic recovery stays delayed when Security recovers early;
and the timing and length of political waves. Read means and local extremes, since national
averages hide local collapses.

### 5.2 Faction scenarios

Controlled scenarios on small synthetic maps, each with an expected behaviour. Those marked ✓ are
in [`tests/factions_test.cpp`](../tests/factions_test.cpp); the cycle-level ones are the harness
modes and robustness regimes above.

| Scenario | Expected behaviour | |
|---|---|---|
| Prosperous body politic | Factions exist and press peacefully without radicalizing | ✓ |
| Elite competition | The elite-oriented faction draws mainly elite support | ✓ |
| Popular immiseration | The relevant commoner faction gains support; unrelated aims don't all gain | ✓ |
| Cultural differentiation | Equal material conditions, different values: support differs for aims that values touch | |
| Political controversy | A healthy society protests an issue without a secular crisis or Security loss, then calms | ✓ |
| Exclusive participation | Shares stay within each population through mobility and deaths; national support is population-weighted | ✓ |
| Fulfilled or ineligible demand | The faction dissolves, its supporters realign, other dissatisfaction persists | ✓ |
| Tiny radical faction | Very radical, tiny support: limited disruption, no nationwide rebellion | ✓ |
| Powerful moderate faction | Large support, low radicalism: real influence without violence | ✓ |
| Resilient state | A large radical faction can protest or fight, but rebellion is far harder | ✓ |
| Geographic concentration | Concentrated support damages its own locations, not the whole country | ✓ |
| Exhaustion waves | Unresolved grievance: violence, a calm trough, renewed violence after exhaustion decays; exhaustion survives faction and owner change | ✓ |
| Compatible coalition | Elite-position and land-reform factions rebel together with conserved supporters | |
| Incompatible coalition | Opposing aims for the same target are never combined | |
| Administrative defection | An aligned region carries its territory into revolt despite mixed local support | |
| Popular uprising | A large commoner movement with little elite support revolts, constrained by local conditions | |
| Loyal stronghold / uninvolved frontier | High Control with sympathy stays loyal; low Control without support never joins | ✓ |
| Capital challenge | Decisive elite opposition in the capital can bring a coup | ✓ |
| Secession | A strong regional independence demand under very weak authority can separate peacefully | |

### 5.3 When a run goes wrong

| Symptom | Look first at |
|---|---|
| Settles into permanent Strain | Strength and lag of Satisfaction → fertility; suppression starting too early or easing too fast |
| Pressure falls but elites don't clear | Elite formation and demotion rates, the wage response, positions, and how long pressure stays low |
| Population rebounds too soon | Satisfaction's recovery speed and target, or too little fertility suppression at moderately low Satisfaction |
| Permanent depression | Whether Satisfaction has a path to recover, and whether lost capacity or elite pressure blocks it |
| Security must stay near zero to work | A remaining direct dissatisfaction → Security path, or weak demographic correction |
| Satisfied societies never protest | The missing issue-grievance input to the radicalism target |
| Every dissatisfied society turns violent | The radicalism target, response rates, and the protest/violence threshold |
| Disorder worsens population pressure | Capacity lost to disorder outweighing demographic relief; check the Security → economy feedback before adding violence |

---

## 6. Known gaps between current implementation and this spec

As of the factions/exhaustion implementation on `develop`, the live C++ simulation matches most of
this spec except for these tracked gaps:

1. **Legitimacy still multiplies elite births** in
   [`secular_cycle_system.cpp`](../src/economy/secular_cycle_system.cpp) alongside elite
   dissatisfaction. Per §4.3, elite biological reproduction should depend on elite dissatisfaction /
   elite income squeeze, not legitimacy.
2. **Elite income per head does not yet feed elite satisfaction**, so the late-fracture wage squeeze
   currently shows up in demotion rather than in elite discontent and radicalism.
3. **Structural turmoil (`country_state.radicalism`) still runs alongside faction radicalism** to
   protect the peaceful path's Commoner Satisfaction feedback during integration. Per §4.4, it
   should eventually be replaced by a validated faction-radicalism aggregate that preserves calm
   exhaustion troughs without prematurely healing Satisfaction.
4. **Food, goods, and epidemics are not implemented yet**, so population peaks near ~1.0× capacity
   rather than overshooting ~1.15–1.20× into food-shortage famines and disease mortality shocks.
5. **Breakaways, conquest, administrative regions, institutional defection and secession are not
   implemented yet**, so civil-war stalemates currently return occupied territory instead of
   fragmenting low-control frontiers.
6. **Tiny high-control states can occasionally simmer** before entering Fracture (~1–2% of runs);
   re-evaluate alongside breakaways and the elite-fertility / elite-income updates.
7. **Three aims, without targets:** Expand Elite Positions, Land Reform and Change Regime, all
   mutually compatible. There are no law, institution, taxation, territorial, autonomy or
   independence aims, and no cultural values feed support, so the cultural, incompatible-coalition
   and secession scenarios in §5.2 can't be tested yet.
