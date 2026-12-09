# Rota Fortunae — War and Holding Specification

> The canonical reference for how war, subjects, and the holding of territory are meant to behave:
> principles, target shapes, causal rules, and verification. Settled with the dev over three review
> rounds on 2026-12-07, merging the pressure model, the subject ladder and explicit campaign steps.
> None of it is built yet beyond what [`DESIGN.md`](DESIGN.md) §9–10 describes.
>
> For architecture and determinism, see [`DESIGN.md`](DESIGN.md). For the cycle that drives
> expansion, fracture and civil war, see [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md). Existing code
> this builds on: [`control.cpp`](../src/countries/control.cpp) and
> [`civil_war.cpp`](../src/countries/civil_war.cpp).

---

## 1. Non-negotiable principles

- **Easy to conquer, hard to hold.** A strong state can take a neighbour's frontier in a season or
  two. Keeping distant, foreign or restless land costs money, strength and attention for
  generations, and the bill comes due when the centre weakens.
- **No armies as pieces.** Strength projects as pressure from held land and moves fronts. There
  are no stacks to move, merge or micromanage.
- **Iterate, never solve.** Fronts, sieges and morale update monthly from current conditions.
  Nothing computes an equilibrium front from an equation.
- **Commitment is partial.** A country sends part of its strength to a war and keeps the rest
  home, as Britain did in North America. What it keeps home, and what every subject sees it
  commit, matter as much as the war.
- **Holding is a judgement of value, not a ledger.** Empires keep land that loses money because
  of prestige, elite posts, legitimacy and claims. Land is let go only when its whole value is
  below its cost.
- **The player sets intent; the AI executes.** Will buys commitment, posture and a theater's
  focus. There is no direct command, so the AI and the player use the same levers.
- **Peace does not disrupt trade,** except by piracy.
- **Plain names.** Name a thing for what it does: Plunder, Avoid battle, Land Doctrines.
- **Fix dynamics, not outcomes.** As in [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md) §1: when a war
  or an empire behaves wrongly, fix the rule that produces it. Never force an outcome with a
  threshold, a reset or a scripted event.

---

## 2. Target shapes

Historical shapes, not quotas. Check them across seeds (§9).

- **Empires rise by conquest and fall from the edges.** When the centre fractures, tributaries stop
  paying first, then clients slip, then high-autonomy regions leave as whole units, taking their
  own subjects with them. The order should be visible on the map.
- **Advances culminate.** Supply thins and attrition grows with distance, so a deep advance stalls
  and is often thrown back (Barbarossa). Winter is quiet.
- **Battles are rare and decisive.** Zero to three in a campaign season, none in deep winter. Many
  wars are decided by one to three battles, and a smaller army can win a war by winning them
  (Alexander against Persia). Most of a war is manoeuvre, sieges and friction.
- **Wars have momentum.** Sides fight on past the point where a ledger says stop: victory feeds
  enthusiasm, sacrifice already made is hard to abandon, and people defending their own land are
  the hardest to make quit. White peace is mostly between evenly matched sides.
- **Preindustrial war favours the attacker** who chooses the time and place, against a defender
  who must cover everything. Fortresses and terrain are what slow an attacker, not a general
  defensive bonus.
- **Nomads raid far more often than they conquer.** Their conquests come in open land and fail in
  mountains, forests and wet or tropical climates.
- **Navies matter mostly as money.** Maritime income and piracy in peace; blockades and landings
  in war; sea control decides whether overseas land can be held at all.

---

## 3. The realm: what a country holds

### 3.1 Tiers

| Tier | Owned | Run by | Owes |
|---|---|---|---|
| Direct land | Yes | The capital | All taxes, at its control |
| Administrative region | Yes, as a vassal | A regional seat | Taxes less a share kept by autonomy; levies |
| Client | No | Its own government | Fixed tribute, levies, its foreign policy |
| Tributary | No | Its own government | Fixed tribute |

An **administrative region** is a vassal type that counts as owned territory (CK2/3-style), not a
client and not core. Any subject can have subjects of its own; an overlord deals only with its
direct subjects. The Raj is the model: an administrative region seated at Calcutta, with its own
regions and princely-state clients. If it defects, its subjects go with it.

### 3.2 Slots and consolidation

Each overlord has a limit on direct subjects. Past it, every direct subject's autonomy creeps up.
The fix is consolidation: group several regions or clients under one new region, freeing slots at
the top at the price of another layer between the capital and the land.

The AI draws regions per country, starting from the map's region tier where there is one, so they
normally follow it. It redraws when territory changes a lot; the player can redraw with Will.

### 3.3 Seats and autonomy

A region's seat is a second source of control: it projects over its region the way the capital
does over direct land, discounted by autonomy. That is how a large empire governs distant land at
all.

**Autonomy** is a stock per region. It rises with distance from the capital, the region's foreign
share and its own strength, an overloaded slot limit, and the overlord's weakness. It falls with
the overlord's pressure at the seat, its legitimacy and its prestige. Autonomy sets the share of
revenue and levies the region keeps. A high-autonomy region is the institutional defector of
[`SECULAR_CYCLES.md`](SECULAR_CYCLES.md) §4.7: it joins a civil war as a unit. Past a threshold it becomes a client in
fact, a separate country. That is the main breakaway path.

### 3.4 Clients and tributaries

A rung holds while the overlord's **coercion** at the subject's capital beats the subject's
**resistance**. Coercion is pressure net of strength committed elsewhere, times prestige.
Resistance is the subject's strength times terrain and legitimacy. Hysteresis keeps an old rung
from flipping on one bad year, so a subject drifts up or down a rung over years, not months.
Committing strength to a far war lowers coercion everywhere, and every subject reads it.

Tribute is a fixed share per rung, for now.

### 3.5 What land is worth

The decision to hold weighs the whole value, not just money:

- **Net income:** taxes and tribute less administration, need (§4.2) and suppression.
- **Prestige:** holding the land says something.
- **Elite positions:** governorships and garrisons for surplus elites.
- **Legitimacy at stake:** the cost of being the ruler who lost it.
- **Claims and cores:** land the dynasty or civilization considers its own.
- **Strategic:** a shorter frontier, a buffer, a port.

Land is released only when its total value is below its cost, and giving it up costs prestige and
legitimacy. Rome keeps Britain at a loss; Hadrian giving up Mesopotamia is the exception. The
ledger map mode shows every part, so the player can see why a drain is kept.

---

## 4. Force: how far strength reaches, and what it costs

### 4.1 Strength

Strength is **standing troops** paid from the army budget, **levies** raised as commitment rises
(costing output and exhaustion), and **retinues**, a share of elites that grows when elites are in
surplus. Regions and clients add levies less what autonomy withholds. Commitment splits strength
between home and each war.

**Land Doctrines** shape how strength performs:

| Doctrine | Open | Hills, mountains | Forest | Wet, tropical | Siege | Supplied by |
|---|---|---|---|---|---|---|
| Steppe cavalry | High | Low | Low | Low | Low | Pasture |
| Levy infantry | Low | Mid | Mid | Mid | Mid | Grain |
| Professional infantry | High | Mid | Mid | Mid | High | Grain, depots |
| Heavy cavalry | High | Low | Low | Low | Low | Grain |
| Irregular infantry | Low | High | High | High | Low | Local |

A country's force is a weighted mix of doctrines, so penalties dilute: Mongol armies brought
engineers and auxiliaries, not only horse archers. Steppe cavalry suffers in wet and tropical
climates partly because composite-bow glue softens, so it needs a climate per location; until the
Köppen data is in the sim, jungle and marsh terrain stand in. Steppe peoples mobilize a far larger
share of their population, and their supply is pasture, which ties their reach to grassland.

### 4.2 Pressure and need

Strength projects as **pressure** from the land a country holds now, thinning with effective
distance on the same graph [`control.cpp`](../src/countries/control.cpp) uses. Every owned
location has a **need**: a garrison base plus exposure (frontier, coast, raid routes) plus unrest.
Summed need replaces today's flat army bill, so frontiers, coasts and restless conquests are what
cost money, and a reason exists to station strength around the realm. Military elite positions
follow the garrisons.

### 4.3 Raids and piracy

Raids need no war. Where a raider's pressure beats local protection, it takes loot, burns capital
and cuts security. Piracy is the same rule at sea against maritime income. Nomads raid because it
pays better than holding; settled states raid too.

### 4.4 Maritime presence and sea control

Each country has a **presence** on each sea location, from its fleet's pressure, its ports and its
shipping. In the first pass presence sets how much of a coast's maritime income is realized and
how exposed it is to piracy. In the trade pass, low presence along a route makes trade riskier and
reduces its flow. In war, enemy dominance is a blockade, and control paths cross a sea only where
no enemy dominates it, which is what makes overseas holdings fragile.

---

## 5. War

### 5.1 The war case

Every war has a case: **reason → aims → stake → commitment cap**.

| Reason | Comes from | Will bear |
|---|---|---|
| Defense | An attack on the country or its core | Everything, once the capital is threatened |
| Restoration | Lost land; a Restoration faction | High cost |
| Expansion | Land, routes, resources, a better frontier; growth in prosperity | Cost up to the land's value |
| Glory | The war-party faction; a ruler needing prestige | Beyond the land's value, paid in prestige and Legacy |
| Opportunism | A neighbour in fracture or at war elsewhere | Little; ends when resistance stiffens |
| Enforcement | A subject stopped paying | Up to the rung's value |
| Suppression | Civil war | Everything available |

Surplus elites push for war through a **war-party faction aim**, which ties war to the cycle:
expansion in prosperity, opportunism against fracturing neighbours.

### 5.2 Aims and outcomes

- **Conquer:** annex into direct land or a region where control allows; otherwise settle for a
  client or tributary.
- **Subjugate:** impose a rung.
- **Plunder:** loot and leave.
- **Restore** and **Enforce:** as named.

### 5.3 Enthusiasm and the review

Each side carries **war enthusiasm**, which is why wars have momentum. It rises with victories
and with sacrifice already made (sunk cost), and starts and stays higher for people defending
their own land. It falls with defeats, with time and exhaustion, and with unrest at home.

The war case is reviewed after every battle, every fallen objective and every winter. A side
sues for peace when its condition (strength, morale, supply, what it holds) is bad **and** its
enthusiasm cannot carry it. So the attacker in an Opportunism war quits early, while defenders of
their homeland fight on after the ledger says stop. White peace comes mostly from two exhausted,
evenly matched sides.

### 5.4 Prestige and Legacy

Victories raise the country's prestige and add Legacy to its stock: half goes to the player at
once, half stays bound to the country until it dies or the game ends. Glory wars are fought for
this, so a Glory case accepts conquests the ledger shows in red.

### 5.5 Theaters, objectives and operations

A war's contested borders are grouped into **theaters** when it starts. They stay grouped until
objectives come within a season's reach of each other. Each theater has a few **objectives**
(fortresses, capitals, ports, passes), each with a hinterland.

Each month, each side in a theater has one **operation**: Take an objective, Seek battle,
Plunder, Hold, Avoid battle, Relieve a siege, Land from the sea, or Blockade. Each side chooses
from its own condition: the strength that reaches the front, morale, supply, season and
enthusiasm. A clearly stronger side seeks battle. An outmatched or shaken side avoids it and gives
up open ground to do so. A besieged garrison draws its field army to relieve it. Both sides keep
winter quarters. The AI chooses; the player sets a theater's focus with Will.

### 5.6 The monthly loop

1. **Season:** activity by month and climate, low in winter.
2. **Supply:** traced from each side's core through land it holds now. Occupied land becomes a
   source after some months, at well below the owner's efficiency. It never adds strength to the
   occupier or removes it from the owner.
3. **Pressure:** committed strength times morale, falling off with supply distance, concentrated
   by the operation.
4. **Attrition:** grows with supply distance and winter.
5. **Front:** each contested location flips by local pressure against its defence (terrain,
   forts), scaled by activity. Fortified objectives accumulate siege progress instead.
6. **Battle:** if one side seeks battle or relieves and the other doesn't avoid it, or avoids it
   and is caught.
7. **Plunder and devastation**, then the war case review (§5.3) when due.

### 5.7 Battles

There is no cooldown. Battles are rare because one needs both sides willing or one side unable to
escape, and an army that has just lost avoids battle until its morale recovers. Pursuit after a
victory sometimes catches the beaten army again.

A battle resolves the friction:

- **Ground:** the loser's land around the field changes hands at once. A fortress there is not
  taken by the battle, but its siege jumps ahead, or is lifted if the relief wins.
- **Hold:** the loser's morale drops sharply. Morale scales both its pressure and its defence
  everywhere, so the front keeps giving way for months.
- **Casualties:** heavy for the loser, light for the winner.
- **The war case:** both sides review it at once.

### 5.8 First pass leaves out

Alliances (a later diplomacy pass), trade routes (the trade pass), and armies as pieces.

---

## 6. Player levers

Each is a command costed in Will; none is a direct order to an army.

- Commitment and posture per war, and home versus away.
- A theater's focus: an objective and an operation.
- Drawing and consolidating administrative regions.
- Releasing a subject or land; annexing a subject.

---

## 7. Fit with the existing simulation

- **Occupation and rebel countries** already exist ([`DESIGN.md`](DESIGN.md) §9). A breakaway is the
  occupier, or a high-autonomy region, becoming the owner; a conqueror occupies before it annexes.
- **Civil wars** ([`civil_war.cpp`](../src/countries/civil_war.cpp)) become the first user of
  monthly fronts. Their yearly front flips and realm-wide strength sums give way to §5.6, and a
  stalemate ends in a breakaway instead of returning the land.
- **Control** gains regional seats as second sources, and sea control gates sea crossings.
- **The army bill** (`army_cost` in
  [`secular_cycle_system.cpp`](../src/economy/secular_cycle_system.cpp)) becomes summed need. That
  retunes the cycle, so check it with the harness.
- **War exhaustion** already builds from fighting; enthusiasm (§5.3) is a separate, per-war stock.
- **Timing:** monthly war, raids and fronts run in the tick driver's day loop on the first of the
  month; autonomy, rungs, tribute and need run in the yearly cycle.
- **New state** (subject relations, military and war stores, occupation age) follows the usual
  rule: in `World`, cleared, and hashed.

---

## 8. Build order

Each step has to show on the map by itself.

1. **The value ledger map mode,** from what exists. No new state.
2. **Monthly fronts for civil wars,** ending in breakaways. That is roadmap step 1.
3. **Administrative regions and autonomy,** so breakaways leave as whole regions.
4. **Need replaces the flat army bill.** Check the cycle harness, crises on and off.
5. **The war case, enthusiasm, theaters and operations,** for conquest. That is roadmap step 2.
6. **Clients and tributaries,** as outcomes of war and of breakaways.
7. **Raids, piracy, Land Doctrines** and climate.
8. **Maritime presence** and sea control in control paths.

---

## 9. Verification

Use the playtest runner over several seeds and read the trajectories and borders, and the cycle
harness for anything that touches the army bill, elites or exhaustion (crises on, crises off, and
the peaceful path, per [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md) §5). Check against §2:

- Conquests happen, and some are lost again within a generation or two.
- When a large empire fractures, subjects leave in the order of §2, and regions leave whole.
- Battles stay rare, cluster in campaign seasons, and decide wars more often than exhaustion does.
- An opportunist attacker against a fracturing neighbour usually gains something; evenly matched
  wars more often end in white peace; homeland defenders outlast attackers.
- Overextended advances culminate and turn back.
- Adding need to the army bill does not break the cycle shapes of
  [`SECULAR_CYCLES.md`](SECULAR_CYCLES.md) §2.

The review page's toy model (one fictional theater) was for judging feel, not tuning. Its rough
outcome mix for an opportunist against a fractured neighbour was the march taken in about three
wars in five, a client in about one in ten, and white peace in a quarter. It had no enthusiasm, so
its defenders sued too fast.

---

## 10. Open questions

1. **Do regions run their own elite positions?** A seat with its own court would absorb local
   elites and take them out of competition for the centre's posts: a pressure valve in the cycle
   and a home for a regional faction.
2. **What sets the subject slot limit?** Administration and era alone, or culture too (the
   Relations value: Kinship cultures with few slots, Impersonal ones with many)?
3. **Do clients count against slots,** or only regions?
4. **When does climate enter the sim?** Horse archers and seasons both want the Köppen data per
   location: with this work, or later?
