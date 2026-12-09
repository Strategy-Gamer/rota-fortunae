# Rota Fortunae — Design

> The architecture's decisions, the reasons for them, and the traps that are hard to see from the
> source. It is not a map of the code (read the code), and it is not a changelog (read git). When a
> decision changes, rewrite the section here rather than appending a second account.
>
> Raw research lives in [`design-notes/`](design-notes/), the economy prototypes in
> [`../Planning/`](../Planning/), and the canonical target specification for secular cycles in
> [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md). Where a decision departs from a note, it says so.

---

## 0. The decisions this doc is built on

1. **The authoritative simulation lives in C++; networking stays in GDScript.** GDScript owns
   *when* (scheduling, ordering, transport); C++ owns *what* (state and math). Singleplayer is a
   one-player multiplayer game where you are your own host.
2. **Systematization is deferred.** Adopt the integer **ID registry** now (§8); *design* the
   stat/modifier engine (§7) but don't build it until real mechanics demand it.
3. **No prediction** (§4.3). Use input latency plus immediate feedback instead.

---

## 1. Core principles (the non-negotiables)

- **Authority, not language, is the real boundary.** GDScript may *describe* a change (build a
  command), but it must never *apply* one to authoritative state.
- **Determinism is mandatory.** Lockstep requires bit-identical results on every machine:
  - All **simulation** math uses `Fixed64`/`Fixed32` ([`FixedDecimal.h`](../src/utility/FixedDecimal.h))
    and [`FixedMath`](../src/utility/FixedMath.h). **Never `float`/`double`.**
  - Iteration order is fixed everywhere state is touched. Never iterate in hash order.
  - Only seeded integer RNG.
  - The **desync checksum is computed in C++** over authoritative state.
  - Geometry and rendering data (pixels, colors, centroids) may be integer or float. It isn't
    authoritative state (§6).
- **Data-oriented storage.** Entities are integer IDs indexing parallel arrays (struct-of-arrays).
  Simulation data never lives in per-entity Godot objects.
- **One source of truth.** Each fact has exactly one authoritative array (for example,
  `owner_country[location]`). Reverse indexes, palettes, ledgers and territory counts are
  *derived* and must be rebuildable.
- **Coarse boundary calls.** Cross the C++/GDScript line with a few big calls ("build this map",
  "give me this location summary", "execute this command"), never thousands of per-entity calls.

---

## 2. The layered architecture

```
GDScript ─ presentation & coordination
  UI · input · camera · map rendering glue
  GameSession (netcode: scheduling, ordering, transport, tick frontier)
  Command factory · submission validation   ·   Game autoload (command bus + world read accessor)
        │
        │  coarse calls: execute_command(type_id, actor_civ, payload) · step_tick() · queries · get_state_hash()
        ▼
C++ ─ SimWorld  (godot::Node, the ONLY registered bridge class)
  owns one  rota::core::World
        │
   ┌────┴─────────────┬───────────────────┐
   ▼                  ▼                   ▼
 Stores            Systems             Queries
 (own memory)      (mutate state)      (read + aggregate + format)
   └──────────────── rota::core::World ─┘
```

**Layer responsibilities (note 02):**
- **Stores** hold plain C++ SoA data plus invariant helpers. They contain no Godot types and no
  cross-store logic.
- **Systems** are free functions over `World&` that mutate state, especially across stores (for
  example `create_country` and `set_location_owner`).
- **Queries** are free functions that read, possibly across stores, and produce answers or
  presentation data. Map modes are queries, **not** store methods.
- **Bridge (`SimWorld`)** translates Godot types to plain C++ and back, dispatches commands and
  exposes queries. It contains no simulation logic.

Keep these directory seams, but don't pre-build empty files. A system or query can start as one
free function next to its store; split it out when it earns it.

---

## 3. Rendering: ID texture + palette

Two stacked sprites share one **ID texture**: each pixel encodes its `LocationID` as RGB. The fill
shader reads a pixel's ID, uses it as an X index into a **1-pixel-tall palette texture**, and paints
that color.

- **Changing map mode** regenerates the small palette row in C++ and updates one texture. No
  geometry is touched, so it's instant.
- **Hover and select** pass `hovered_id` / `selected_id` as shader uniforms. They cost no CPU per
  frame.
- **So any new visualization is just a new palette builder** in `map_modes.cpp`. The rendering path
  is already general.

### 3.1 The physical-world renderer (prototype)

A landscape view of the map (terrain, forests, fields, towns, roads) is being prototyped as a
separate library, `rota_physical`, with its own API class. `PlanetWorld` draws the sim's whole
map, on the sim's own location IDs, as one strategy map streamed around the camera from the whole
map in to about 100 m per pixel. It reads a per-location snapshot of sim state and never writes
back. It uses floats, because nothing in it is authoritative, and it runs standalone on mock data
today. Decisions, measurements, running it, and
the proposed path into the game are in [`WORLD_RENDERER.md`](WORLD_RENDERER.md).

---

## 4. The command pipeline

Every mechanic the player or AI can trigger is "add another handler" on this path:

```
UI / AI  →  command dict (type_id, player_id, local_seq, payload)  →  Game.submit
Host: validate submission → assign exec_tick = current + input_delay → broadcast
On exec_tick, every peer, in deterministic order (player_id, local_seq):
   sim_world.execute_command(type_id, actor_civ, payload)
   → C++ dispatch table → handler → system fn mutates stores → render_dirty bits set
   (a refusal returns its reason, and the session logs it; the state is unchanged)
Periodically: sim_world.get_state_hash() → desync check
```

### 4.1 Command handler split

| Concern | Lives in | Why |
|---|---|---|
| Command construction (factory) | GDScript | UI-facing and changes often |
| Submission validation (format, permission, spoofing) | GDScript | Cheap, and happens before the network |
| **Authoritative execution** | **C++** | Mutates the authoritative world |
| Execution validation (is this legal *against world state*?) | **C++** | Needs world state |

Dispatch lives in C++ only. One list, `ROTA_COMMANDS` in [`command.h`](../src/core/command.h),
gives each command its name, ID, handler and payload fields; the enum, the dispatch table and the
`CMD_*` bindings are all generated from it, so they can't drift. A payload with a field its command
doesn't declare is refused, so a misspelt key fails instead of running with the field missing.
Because prediction is cut, there is no GDScript predictor registry. One table is all that's needed.

### 4.2 Command type-IDs are a cross-language contract

The command IDs in [`command.h`](../src/core/command.h) are shared by two languages: `SimWorld`
binds each as a `CMD_*` constant, and `describe_commands()` tells GDScript each command's fields.
If the two sides drift, you get **silent desyncs**. The boot test (`project/Tools/boot_test.gd`,
run by `tools/check.py full`) submits every command through `Game.submit` and fails if one has no
factory, sends other fields than its command declares, or never reaches execution.

- **C++ is the source of truth.** GDScript reads the bound constants and never hard-codes numbers.
- **Explicit numbers with domain gaps.** The ranges are documented on the list itself.
- **Never renumber or reuse an ID.** Saves, replays and networking depend on them. Retire an ID
  by leaving a gap. Every integer GDScript reads is bound from one table in
  [`contracts.h`](../src/core/contracts.h), and [`contracts.txt`](../tools/contracts/contracts.txt)
  records each value (and the draw streams); `tools/check.py` fails if one changes or goes
  unrecorded.
- **Keep payloads to integers and IDs.** No Godot object state, since a payload has to survive the
  network and a save file. `SimWorld` decodes the payload into plain named integers before any
  handler sees it, so the sim compiles without godot-cpp.

### 4.3 No prediction (supersedes note 01's prediction section)

In a pausable grand-strategy game, commands land within 1–2 ticks (tens of ms), which nobody
notices. Optimistic prediction isn't worth its complexity or the "looked like it worked, then
didn't" jank. Factorio and Paradox both use plain input latency.

- **Default:** the UI reads confirmed state through `Game.world.get_X()`.
- **Immediate feedback is not prediction:** acknowledge the *input* (button press, "queued"
  marker, ghost outline) without faking the *result*.
- **Bespoke only:** add prediction for a single action only if that interaction ever feels laggy.

---

## 5. The simulation-backend seam

`GameSession` talks to the world through a narrow interface implemented by `SimWorld` and fronted
by the `Game` autoload: `execute_command`, `step_tick`, `get_state_hash`, `take_render_dirty`, and
read-only queries. `GameSession` drives *when*; `SimWorld` owns *what happens*. This is note 01's
"SimulationBackend" and note 02's "bridge". They are **the same seam**, so don't build two.

**The playtest runner shares the game's sim path.** `project/Tools/playtest.gd` builds a
`SimWorld` from the same map image and the same seeded scenario generator. It then skips the clock
with `advance_years`, which keeps the day loop in C++. The game ticks through `on_tick`. Both
step through `TimeProgression::advance_day`, so **all per-day sim logic belongs in
`advance_day`**. Anything placed in `on_tick` around it would run in the game but not in the
runner. The game and the runner can't be compared by hash, because the runner never advances the
sync clock; they agree on the sim's outcome by date.

**The cycle harness tunes the sim without Godot.**
[`tools/cycle_harness`](../tools/cycle_harness/cycle.py) compiles the sim sources natively against
the same map and scenario generator, runs many seeds in parallel, and reports the cycle's shape and
the yearly flows in and out of commoners and elites by phase. It builds generated copies of the cycle,
faction, and civil-war sources in which every `const Fixed64` reads an environment override, so any
constant can be swept without a rebuild or a game change. `--hold-radicalism`, `--grievance`,
`--start-density` and `--growth` are test interventions. With none of them and nothing overridden, its
final state hash equals the playtest runner's for the same seed and years; `tools/check.py full`
checks it. The flows come from the **cycle ledger** (`World::cycle_ledger`), which the cycle rewrites every year
and nothing in the sim reads, so it is derived and unhashed; it doubles as the hook for showing
those flows in game.

---

## 6. Determinism & the fixed-point line

- **Authoritative simulation quantities** use `Fixed64`/`Fixed32`. That means anything that feeds
  the checksum or the economy.
- **Geometry and rendering data** use ordinary `int`/`float`. It's not authoritative and not
  hashed. Don't promote geometry to fixed-point just because it shares a `LocationID` with sim
  data; keep the stores separate so this line stays crisp (note 02 §9).
- The checksum covers *all and only* authoritative state, in a fixed order. **Each store has its
  own `feed_hash(Hasher&)`**, composed in order by `rota::core::state_hash`, which is what makes
  "which store desynced?" debuggable later. Feed **fixed-width integers only**: bools as a byte,
  never `int`/`size_t`, never floats.
- **Derived data is not hashed**, for example `location_count` or the cycle ledger. Neither are
  presentation state such as render-dirty flags, or cold archives such as dead-country records.
- **Each store lists its fields once** (`for_each_field`), and its initialization, `clear` and
  `feed_hash` all read that list. A `sizeof` assert fails the build when a field is added outside
  it, and `tests/wiring_test.cpp` checks that every field moves the hash.
- **What must hold between ticks is code**, in [`invariants.cpp`](../src/core/invariants.cpp):
  store sizes, slot bookkeeping, ownership and value ranges. Checked builds (`ROTA_CHECKED`, used
  by `check.py` and the harness's `--checked`) abort at the first break, and the playtest runner
  checks every year.

**One integer code path on every compiler.** The game DLL builds with MSVC, which has no
`__int128`, while the standalone tests build with g++. `Fixed64` multiply and divide (and
`fmath::sqrt`) therefore use `detail::U128`, a 128-bit type built from 64-bit halves, on every
compiler. **Never add `__int128`, compiler-specific branches or floats to fixed-point math**: two
paths means two answers, and the tests would only prove one of them. Both test files print a
digest of their results, and `tools/check.py full` builds them with g++ *and* MSVC and compares
the digests.

**Keep hot-path products narrow.** Multiply and divide take a plain int64 path when the product
fits in 64 bits, and the U128 path (with a 64-step long division) otherwise; both give the same
exact result, so the choice is only about speed. `tools/prove_fixed64.py` (run by `check.py fast`)
proves with Z3 that the guard choosing the plain path never admits an overflow. Fine per country, ruinous per location: in the
first cycle port, multiplying two headcounts as `Fixed64` sent ~6 operations per location-year down
the long division and cost more than everything else combined. Keep headcounts as integers
(`Fixed64 × int64` is one multiply), and form ratios before scaling. Likewise, don't evaluate a
series (`exp`, `sqrt`) per location: sample the curve once with `fmath::SampledCurve`, and build
that on first use, never during static init, because `fmath`'s constants live in another
translation unit.

---

## 6.5. Presentation refresh & map-mode ownership

The sim mutates state in C++, but the palette is rebuilt in Godot, which won't know it's stale. The
bridge is a **dirty flag**, not signals:

- A system marks what it changed: `world.render_dirty |= DIRTY_POLITICAL`.
- After the tick, `GameSession` calls `take_render_dirty()` (which returns the mask and clears it).
  The renderer rebuilds only if its active mode's bit is set.
- **Dirty flags are presentation state and are never hashed.** Peers may refresh at different real
  times without desyncing.

**Map-mode ownership:** palette generation is a C++ query (`map_modes.cpp`), so C++ owns *what the
palette is*. Active-mode selection, texture and shader belong to the GDScript `MapRenderer`, which
owns *when and how to show it*. Mode IDs are defined once, in `rota::map::MapMode`; SimWorld binds
them as its `MAP_*` constants, and GDScript never hard-codes the numbers. The renderer rebuilds the
active mode's palette on any dirty bit, since most cycle modes change every year.

**History for graphs is presentation state.** `CycleHistory` (GDScript) samples every country once
per new year through the batch `get_country_summaries()` query. The sim doesn't need the past, so
the history stays out of `World`: it is never hashed, and it starts empty after a load.

---

## 7. Stats & modifiers — designed now, built later

Note 04's stat/modifier engine is the right *eventual* shape, but building it now would be
premature generalization, since there are no mechanics to validate it against. Once about five real
stats exist and adding the next one hurts, extract the engine from the working code.

**The agreed shape:**
- A **stat** is data: `id, scope (location/country/civ), kind (stored/derived/accumulating), clamp,
  cadence, rule`.
- One **`get_stat(entity, stat_id)`** is the single read path: base (or derived formula), then
  modifiers in fixed order, then clamp.
- **Modifiers** are first-class: `(target_stat, op ∈ {ADD,MUL,MIN,MAX,OVERRIDE}, value, source,
  condition, duration)`. Laws, techs and events *emit modifiers* rather than hand-writing math.
- **Base evolution** (per-tick drift and decay) is kept separate from the **final value** (after
  modifiers).
- Every stat value that feeds the sim is **`Fixed64`**. Note 04 used float; this corrects it for
  determinism.

**Until then:** hardcode the handful of stats a mechanic needs, as plain SoA arrays in their store,
updated by an explicit system.

---

## 8. The ID registry

Every "type" of thing (command types, stat IDs, goods, buildings, pop classes) gets a **stable
integer ID**, and runtime code uses ints, not strings. Data-authoring tools may stay string-based,
with a load step mapping strings to ints once. It costs little to adopt early and is painful to
retrofit. It also makes the boundary trivial (everything crossing is already an int) and makes the
command contract (§4.2) well-defined.

---

## 9. Entity lifetimes

Choose the lightest storage that fits each store's churn (design-notes/05):

- **Locations: stable, never deleted.** A plain SoA vector indexed by `LocationID`. They come
  from the map image, and two files beside it (`<map>_locations.txt`, `<map>_straits.txt`) give
  each one's kind, terrain and scale, and the strait crossings. The map is EU5's at half size, in its
  Gall stereographic projection, so each location's metres per pixel in x and y follow from its
  latitude; adjacency edges are in km from those. [`tools/eu5_import`](../tools/eu5_import/) writes
  the files from an EU5 install, with a fourth giving each location's climate, vegetation and
  topography for the renderer; it and the EU5-derived data are temporary and go before release. **Only land is ever owned.** Sea is crossed, never
  held, and it stays in the adjacency graph so routes and fronts can cross water (Ireland, Corsica);
  impassable land is neither owned nor crossed. The world wraps east-west. Adjacency and kinds are
  map input like geometry (§6): not hashed, built in a fixed order.
- **Countries: low churn, stable IDs.** Countries rise, fall and fragment, but they are few, their
  rows are wide, and they are referenced **by ID-as-index** (`owner_country[loc]` indexes the
  country arrays). So:
  - The SoA stays indexed by `CountryID`, with a **free list** so array size tracks peak
    simultaneous countries, not cumulative ones.
  - An `alive` tombstone means "this slot is occupied". *Having territory* is derived from
    `owner_country`; it is never stored as truth.
  - A **generation** per slot is bumped on free. `{id, generation}` is a country's permanent
    historical key and guards against stale references.
  - Dead slots are reset to defaults, so the checksum doesn't depend on history.
  - **Never dense-pack or swap-remove.** Reordering would break every ID-as-index reference.
- **Lifecycle is a set of world-level systems** (`country_systems.h`). `CountryStore` is the sole ID
  authority. Sibling per-country stores keep no free list of their own; the create and destroy
  systems reset them in lockstep.
  - **Destruction is deferred:** systems *mark* a country, and the tick driver sweeps marked
    countries after each day's systems have run. No system ever sees a slot freed mid-loop.
    Destroying a country unowns its land and archives it in an append-only, unhashed
    `DeadCountryRecord` list.
  - **Reviving** allocates a *fresh* slot from an archived record, since the old ID may already be
    reused. The old record stays in the archive as history.
- **A rebel side is a country** (`rebels_against` names whom it fights), created when a civil war
  starts and destroyed when its rising ends. It owns nothing: the land it holds stays owned by the
  country it fights and is **occupied** (`occupier`, invalid unless someone other than the owner
  holds it). Destroying a country ends its occupations, and changing a location's owner ends
  any occupation there. Secession and conquest reuse this: a breakaway is the occupier becoming the
  owner, and a conqueror occupies before it annexes.
- **The first high-churn store** (pops, units, transient orders) is where the full kit earns its
  place: sparse-set IDs, swap-remove and batched deletes. Those aren't referenced by ID-as-index,
  so dense reordering is fine.

---

## 10. The secular-cycle simulation

> Target trajectories, causal ideals, regime benchmarks, and known gaps against the ideal live in
> [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md). This section records how the current C++ simulation is
> structured and the implementation traps around it.

The model began as `FinalSim` in [`Planning/new_model.py`](../Planning/new_model.py) (with
`economy.py` and `extra_functions.py`), ported to
[`secular_cycle_system.cpp`](../src/economy/secular_cycle_system.cpp) with its update rules, their
*ordering* and its parameter values. **The C++ is now the model**, and new rules are designed here,
not in the Python first. FinalSim's unrest has since been replaced by satisfaction and radicalism
(below); the population, wage and elite-mobility rules are still FinalSim's. One tick is one game
year (`on_yearly`).

**The location/country split.** FinalSim fuses a location's economy and its state into one unit.
The game separates them (per `Planning/Rota Fortunae_ Civilizations.txt`):
- **Per location (the default):** commoners, elites, this year's commoner and elite income,
  security, each class's satisfaction, exclusive faction support shares and conflict exhaustion per
  class, and active effective radicalism and local political violence (after suppression).
- **Per country (only the state):** legitimacy, structural turmoil propensity (`radicalism`),
  treasury, phase, this year's state positions, domestic factions, conceded policy levels (patronage
  boost and land reform), rebellion cooldown, and active rebellion/coup state.
- **Aggregation connects them.** Budget inputs (income, elites, positions, the suppression bill)
  are sums over the locations; faction support and exhaustion aggregate weighted by actual local
  class headcounts. The phase reads *commoner-weighted means* of the relative wage and active
  effective radicalism, so a country's phase follows its typical location, not its worst.
- **Country→location couplings**, flowing forward within the year: faction radicalism maps to each
  location through that location's actual class support for each faction; suppression is spent **per
  capita** (the country's suppression ÷ its commoners comes off each location's radicalism and
  violence); and **state positions** (military plus funded patronage) are split by each location's
  share of the country's elites, because they are nationally competitive.
- **Control scales the state's reach** (not in FinalSim). Each location's control is 1 at its
  owner's capital and halves every fixed effective distance (about the two weeks' travel that
  bounded pre-modern empires): the shortest path over land the owner holds and the sea, where each
  km costs by terrain (mountains and jungle several times open ground, sea like open ground) and
  foreign, occupied or impassable land is never crossed
  ([`control.cpp`](../src/countries/control.cpp)). Collection, the per-capita suppression a
  location receives, and its elites' weight in the competition for state positions are all
  multiplied by it, so the frontier pays less, is policed less and is shut out of the court. The
  army's suppression bill likewise counts only the radicalism it can reach; billed for the whole realm,
  a sprawling state went bankrupt policing a frontier it couldn't touch and never calmed its core.
  Occupied land has none. Control is recomputed each year from ownership, occupation, capitals and
  the map; it is never stored. A capital is always owned by its country: losing it leaves the
  country without one, and with no control anywhere. Where the capital moves instead is undecided.
- **Rebellions and coups come from factions** ([`factions.cpp`](../src/countries/factions.cpp)),
  replacing the old random crisis rolls and country war-weariness lull. Rebellions speed the way out
  of fracture but aren't required: with rebellions and violence off every country still clears its
  elites through births.
- **Unowned land sits out** the cycle entirely until a country owns it.

**Step order** keeps FinalSim's sequence as linear passes. Each location pass streams through the
location arrays in `LocationID` order and reads or sums into its owner's row of a per-year
`CountryYear` table. That table is small and hot, so a location's country fields sit together in
one row instead of one array per field. The country steps run between the location passes, in
ascending `CountryID`:

population and economy (locations) → fiscal and legitimacy → satisfaction (locations) →
structural turmoil and resilience → factions (local support, radicalism, activity, concessions,
coups/rebellions, local effects and violence exhaustion) → civil wars (locations) → conflict
effects and elites (locations) → phase.

The one-year lags are the review-critical part: security reads *last* year's local political
violence; the army bill, collection and legitimacy read *last* year's effective radicalism; and the
commoners' satisfaction target reads structural turmoil (`country_state.radicalism`).

**Births can fall below deaths** (FinalSim's lowest birth rate couldn't). Births fall as population
nears the effective cap, but at FinalSim's floor an overfull country barely shrank (about −0.1% a
year): its wage stayed low, commoners kept being promoted into the elite, and it never left
fracture. So insecurity and discontent shrink a people through its births, a generation late,
rather than by killing a surplus. Extra deaths beyond the cap did that before, and on a cap that
discontent and insecurity both cut, they took half a fracture's population.

**Satisfaction and radicalism.** Satisfaction is a people's view of society and where it is going,
not of the government; radicalism is the willingness to act by extraordinary means. Each class has
its own satisfaction per location, a stock that moves toward a target: commoners judge their
relative wage and the country's radicalism, elites their felt overproduction. It falls fast and
recovers slowly, and not at all until the target clears a stickiness level, so it stays low after
conditions start to improve.
- **Dissatisfaction lowers the effective cap** (with security), so it lowers the level where births
  equal deaths, not growth well below it: a discontented people far from its land's limit still
  grows quickly. Mild dissatisfaction hardly moves it; severe dissatisfaction disproportionately.
- **Fertility follows a generation late**, standing in for the age structure: the parents of this
  year's children were born a generation ago. That momentum carries growth past where conditions
  turn, and keeps births low for decades after a crisis, which makes the boom and the crash.
- **Dissatisfied elites raise fewer heirs**, as commoners do (on top of FinalSim's scaling of elite
  births by legitimacy).
- **Commoners must see the turmoil**, not just their wage. With wage alone, a country without
  violence became a regulator: population settled at the wage where commoners turn dissatisfied,
  elites stalled there, and nothing ever recovered. Radicalism is mostly elite discontent, and it
  and legitimacy feed each other, so it carries the elite crisis's memory into births. It is a
  vicious circle by design: a radical society discontents its people, who radicalize it further.
  The cost is that a passing grievance dents commoner satisfaction while it lasts. A high wage
  doesn't buy the turmoil off, so commoners stay discontented through a fracture even as their
  wages recover. Without violence that is all that keeps the land from refilling before the elites
  clear, so weighed too lightly the peaceful path stalls.
- **Wage misery alone leaves commoners about half content at the population's peak**, so the
  population grows on through strain and turns down only as the turmoil comes. Wholly miserable
  from the wage alone, it peaked early in strain and was already falling when fracture began.
  Letting the effective cap ignore wage misery instead (density already shows it) left nothing to
  stop the population short of well past capacity.
- **Elites move radicalism far more than commoners**, since elites carry political and military
  power; discontent below a tolerance stays in ordinary politics, and legitimacy holds a share of
  the rest back. Only radicalism past the violence threshold (riots, clashes, low-level insurgency)
  damages security or kills elites; below it is advocacy and protest. So security recovers within
  a decade once violence ends, and no longer has to stay low to keep the land empty.
- **Elites stay dissatisfied until they are nearly cleared, and a state can't regain legitimacy
  while they are.** Otherwise a fracture fizzled: as violence ebbed, legitimacy recovered and
  radicalism died with the elites still well over their positions, their births resumed, and the
  next boom began from there, so the phase read one fracture across cycles.
- **Once the elites clear, the country calms within a few years.** Elites regain satisfaction
  quickly once the surplus is gone (still not at all until most of it has), and radicalism fades
  faster than it builds. Otherwise violence ran on for decades after the elites cleared, deepening
  the crash of both classes.
- **Suppression is weaker than FinalSim's**, because legitimacy now also holds radicalism back. At
  FinalSim's strength a small legitimate state, wholly within the army's reach, never turned
  violent and its elites stalled far over their positions.
- **The commoners' satisfied wage must sit above the elites' demotion wage.** Below it, a peaceful
  crisis settles where elites neither promote nor demote, and they never clear.
- **Factions carry domestic politics and violence** ([`factions.cpp`](../src/countries/factions.cpp)).
  Each country's commoners and elites divide exclusively across concrete aims (plus an unaligned
  remainder) at each location, so supporters never double-count and coalitions add cleanly. Each
  faction has its own persistent radicalism (from supporter discontent, aim hardship, acute
  grievances, legitimacy and supporter exhaustion) and activity (`Advocacy`, `Protest`, `Violence`,
  `Rebellion`). Only `Violence`/`Rebellion` damages local security and causes elite attrition;
  `Advocacy` and `Protest` exert political pressure and modest fiscal friction without hurting
  security.
- **Population-level conflict exhaustion drives 30–40 year sawtooth waves** without healing
  satisfaction. Exhaustion builds locally from active political violence and war fighting (not
  protest) without suppressing radicalism until crossing a trauma threshold (`EXHAUST_ON`), which
  flips a per-location hysteresis switch ON. While active, the switch strongly suppresses target
  radicalism—driving violence to zero and letting security recover for ~17–19 years (roughly half
  of each 35–38 year wave)—until exhaustion decays below `EXHAUST_OFF`, allowing a new wave to
  erupt if structural pressures remain unresolved. Both the exhaustion stock and switch survive faction turnover and ownership
  change. Meanwhile, the state's policing bill (`army_cost`) still pays for underlying mobilization
  potential (`max(effective_radicalism, structural radicalism)`), so a deep calm trough does not
  let a fractured state refill its treasury and buy off excess elites prematurely.
- **Concessions must not hide structural overproduction.** Autonomous concessions (`Expand Elite
  Positions`, `Land Reform`, `Change Regime`) create real fiscal and distributional trade-offs, but
  patronage boost only increases absorption of *excess* elites out of available treasury and cannot
  make elites feel satisfied while structural overproduction remains high.
- **Test the peaceful path** with `--no-crises` and `VIOLENCE_ON` near 1 in the harness: cycles
  there are longer and shallower (about 200 years, population down over a quarter) and must still
  clear the elites with zero stuck fractures.

**Civil war on the map** ([`civil_war.cpp`](../src/countries/civil_war.cpp)). Compatible violent
factions form a rebel coalition once combined revolutionary power and radicalism overcome state
**Resilience** (derived from legitimacy, elite satisfaction, security, control, and army solvency).
Decisive elite opposition in a collapsing capital can trigger a palace coup; otherwise a civil war
ignites. Locations join the rebellion where local coalition support and intensity overcome local
control and resilience (plus an adjacency clustering pass); low-control locations with negligible
support never join. Each war year drains treasury, builds local war exhaustion, kills elites across
the realm, and fights on every front using elites plus a small commoner mobilization share. A
decisive victory (taking the capital enacts coalition aims) or stalemate ends the war, applies a
post-war exhaustion pulse, and returns occupied territory (no permanent border changes yet).

**Cycle shape** (measure it with the cycle harness, §5). The target is the full cycle of about 150
years that England, France and Rome show, driven by population and elites together; one near 80
years would mean elites alone drive it. Read today's period from the harness (`cycle.py
summary`, or the metrics recorded in `tools/check_baseline.json`); the elites swing three to four
times over it.
- **Strain lasts decades.** The population grows on, slowing, to a peak late in strain a little past
  the land's capacity, while the elites multiply severalfold; elite discontent turns radical only
  when it outgrows the tolerance.
- **A fracture runs for generations.** Population falls by about a third over it and the elites
  by nearly two thirds, mostly by demotion and violence. Crises are occasional: room for a few
  civil wars, not a revolt every few years. Late in it the commoners' wages are high again, and
  what violence is left is the remaining elites' (Turchin's squeeze).
- **The land refills while commoners regain their satisfaction**, which lags the wage and the
  turmoil, not security.

**Two traps.** A huge low-control empire can settle into a simmering equilibrium: radicalism just
past violence, legitimacy middling, and elite births balancing demotion for centuries, because its
treasury never breaks over the frontier it doesn't bill. How strongly radicalism erodes legitimacy
(`LEGIT_RADICALISM`) is what tips it out. And the commoners' wage band trades the peaceful path
against cycle length (above). After retuning satisfaction, radicalism or legitimacy, check the
harness's long fractures with the crises on and off, and the peaceful run.

**Units.** Population is in **whole people**. Each location has its own capacity, the people its
land supports (FinalSim's cap of 1), which is both its jobs and its population's limit; every
location starts at `DEFAULT_CAPACITY` until something gives it its own. Absolute parameters
(`army_base`, `mil_positions`, elite positions) scale per head of capacity, so apart from control a
100-location country behaves like a 1-location one; control is the one deliberate penalty on
size. Fractional changes in
commoners and elites become whole people by **keyed stochastic rounding**: the fraction is added as
one person with that probability, drawn from `keyed_hash(seed, year, stream, id)`. So there is no
stored remainder and no RNG stream whose call order matters. Crisis rolls use the same keyed draws.

**Deliberate departures from the Python at the port:**
- New countries start at legitimacy 1. FinalSim's `__init__` resets it to 0 (line 165), which only
  changes its first ~20 years.
- Inactive paths were left out: war deaths (`k_war = 0`), famine, epidemic and bankruptcy (rate 0),
  and the carrying-capacity window (capacity is static). Add each when a mechanic needs it.
- The random scenario seeds each country's starting population (0.4–0.9 of capacity), or every
  country would enter strain in the same year.

**Porting traps:**
- Python's `1e-8`/`1e-9` division guards round to **zero** in `Fixed64`. Use a representable floor
  instead (one person, for example).
- Python's true division `/` and integer division `//` differ. `np.clip` becomes `std::clamp`.
- **The C++ no longer tracks FinalSim.** At the port, with the crises off, a country's trajectory
  matched it to about four significant figures over two centuries; satisfaction and radicalism
  ended that, so there is no longer a Python reference to check against.
- Two traps from `Planning/limitations.md` still apply: population must approach carrying
  capacity, and suppression must not be so cheap that the crisis never fires.

**Fixing the model:** when the sim misbehaves, fix the update rule that produces the wrong
trajectory. Never redefine phases or thresholds, and never add catches, bleeds or resets to force
the outcome. Phases are read-outs painted over the dynamics.

---

## 11. Roadmap

**North star: empires visibly rise and fall.** A viewer presses play and within minutes *watches*
civilizations grow, strain, hit crisis and collapse. That has to show on the map, not just in a log.
"Rise and fall" is only visible if states change on screen when they collapse, so a **minimal
collapse mechanic is core, not stretch**.

**Definition of done for the prototype:**
1. Load a scenario with several countries placed on the map.
2. Press play; time advances at speeds 1–6, paced so a full cycle plays out in **minutes**.
3. Populations grow, wealth accumulates, elites overproduce, radicalism climbs, and states hit crisis
   and **visibly collapse** (fragment, lose cohesion or reset elites), then recover.
4. Map modes for population, wealth, satisfaction, radicalism and political update live, along with a country panel
   showing the selected state's trajectory.
5. The player can issue **2–3 real commands** that visibly nudge the cycle.

**Done:** the cycle (§10) in every country, map modes and the trajectory panel, the EU5-based map
with adjacency and routes across the sea (§9), control from the capital, civil wars on the map
(§10), the cycle harness and ledger (§5), satisfaction and radicalism in place of unrest (§10), and
domestic factions with exclusive local support, exhaustion waves, minimal concessions, coups, and
coalition civil wars (§10).

**Next, in order.** Each step has to show on the map by itself, and each retune is checked with
the harness, crises on and off, including its long fractures. How war, subjects and holding
territory work, and the finer build order for both steps, is in [`WARFARE.md`](WARFARE.md):
1. **Breakaways:** when a civil-war crisis runs out, rebels holding low-control land secede as a new
   country instead of handing it back: the occupier becomes the owner (§9), with a capital of its
   own. This is the first border change the sim makes by itself. Decide first:
   - **What a rebel victory means.** Today, taking the capital only ends the war and its crisis;
     nothing changes hands. A new dynasty (the rebels take over the state) is the obvious reading.
   - **Where a lost capital moves.** A country that loses its capital has no control anywhere
     (§10) until this exists.
   - **Which land secedes.** The stalemate rule above is the hook; control and distance from the
     capital decide what is far enough to go.
2. **Conquest:** a war between countries is the same occupation and fronts with a foreign enemy;
   `is_front` and the war's strength sums are the places that today assume both sides share an
   owner. It needs a **starting AI** for who declares war on whom and when, tied to the cycle
   (expansion in prosperity, opportunism against fracturing neighbours) through the war case in
   [`WARFARE.md`](WARFARE.md) §5, rather than a separate strategy layer. Overextension ("too
   expensive to hold together") is balanced here, not before. Then **shallow AI** (a few automated reactions, such
   as raising taxes under fiscal stress) and 2–3 player commands. Pacing is tuned so a cycle reads
   in minutes.

**If ahead, pull in first:** (1) **terrain beyond land and sea** (vegetation, rivers,
elevation), because the map is the primary lens; (2) **better AI**, so states feel governed and not merely cycling.

**Cut to stretch:** pretty UI · curved labels and JFA-SDF borders (design-notes/06) · cultural
values and traits · deep country mechanics · cohesion modelling beyond the minimal collapse ·
multiplayer · regions tier · pops-by-civ · the full economy (consumables, urban, capital, trade,
migration) · partial-map re-evaluation on territory change.

---

## 12. Open debt

- **Border shader never wired to `id_tex`.** Borders are unrendered. Bundle this with the map-mode
  cleanup.
- **Scenarios are random only.** Authored scenarios (a fixed start date, chosen countries and
  borders) don't exist yet.
- **Tiny states can simmer before their fracture.** A country of a few locations, all within the
  army's reach, can hold radicalism about the fracture line without violence for a century or more
  before it collapses (one or two in a hundred). Huge low-control empires no longer stall (§10's
  trap), but recheck both after breakaways.
- **Population can't overshoot the land far until goods exist.** It peaks a little past capacity
  (the pressure gauge's 0.8 is capacity). A real Malthusian overshoot needs food to run out, and famine, not merely
  being overfull, should be what breaks commoner satisfaction then.
- **Elite satisfaction reads only felt overproduction**, not elite income per head, so the squeeze
  on elites late in a fracture shows in demotion rather than in their discontent.
- **Legitimacy still multiplies elite births** alongside elite dissatisfaction; per
  [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md) §4.3, elite biological reproduction should depend on
  elite dissatisfaction / income squeeze rather than legitimacy.
- **The cycle ledger isn't shown in game.** It is the hook for a panel of a country's flows.

## 13. Explicitly NOT now (guard against scope creep)

Prediction (cut, §4.3) · threading or a job system (until a profiler shows a freeze; then
parallelize *within* a tick with a fixed merge order) · stat/modifier/effect/trigger/scope engines
· an event bus · a flow model · a location→pixel reverse index ·
multiple Godot API objects for the sim (the renderer prototype's separate library is the one
exception, §3.1) · dedicated server mode. Each is noted so it isn't forgotten; none is a
prerequisite for the roadmap.
