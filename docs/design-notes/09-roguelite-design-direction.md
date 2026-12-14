# Rota Fortunae: Civilizations — Possible Roguelite Redesign

**Status:** Exploratory design discussion, **not an approved redesign**.  
**Purpose:** Context for Claude Code (CC) to help evaluate whether and how to move from the existing civilization-level god-game design toward a more directly playable, country-focused grand-strategy roguelite. CC has been working under the older assumptions. **Analyze the implications before changing or implementing anything.**

## 1. Why reconsider the current design?

The original concept is a civilization-focused 4X / grand-strategy / god game, strongly influenced by cliodynamics. The player controls a persistent **civilization**, while **countries** are temporary political entities that typically act autonomously; the player influences or sponsors them through Civilizational Will (CW). Countries rise, prosper, face secular crises, collapse, split, or get conquered, but the civilization continues.

The new thought is to prioritize **fun and player agency over fidelity to historical simulation**. The most exciting part of many Paradox campaigns is the early-to-middle game: taking a small or middling power and building an empire. Once the player is overwhelmingly dominant, the game often becomes less interesting. What if Rota Fortunae deliberately let the player enjoy that empire-building arc *multiple times in the same persistent world*, instead of spending most of the campaign watching the simulation or managing one gigantic state?

This would likely mean shifting somewhat away from the hands-off god-game concept, while **retaining** the civilizational perspective, rise-and-fall theme, and underlying historical dynamics.

## 2. The proposed core loop (user's example)

This is a possible *emergent campaign narrative*, not a fixed sequence every playthrough must follow:

1. **Start campaign.** Select a civilization, then pick one of its existing starting countries, or potentially found a country in an unclaimed region populated by your civilization.
2. **First country/run:** Start relatively small and build an empire through expansion and development.
3. Experience perhaps **one or two secular cycles**; this first country eventually collapses. It may be advantageous to let the first empire end relatively early instead of investing heavily in preserving it.
4. **Between runs:** Adjust culture somewhat, benefit from partially diffused technologies, and use the newly accessible Legacy to prepare the next political project.
5. **Second country/run:** Begin from an entirely new tag with stronger initial cohesion, spending accumulated Legacy to give it a more powerful start. Build a much grander empire.
6. Sustain the large empire through difficult secular cycles, extracting substantial Legacy while trying to keep it together. Experience major civil wars and eventually potential collapse or foreign conquest.
7. **Period of foreign domination:** An occupying empire is initially too strong to challenge. Tend to remaining independent minor countries of your civilization while waiting for circumstances to change.
8. Sponsor a revolt even if it will probably fail, **not necessarily to win independence immediately but to bleed the occupying empire**. The rebellion is defeated but may still have served the wider civilization's interests.
9. Later, as the occupier weakens further, heavily invest in a surviving minor country. Use it to reconquer much of your people's territory, driving back the foreign empire.
10. **Modernity:** Shift emphasis toward dramatically scaling the economy, becoming extremely wealthy, and possibly concluding with a largely peaceful, prosperous civilization rather than further conquest.
11. End the campaign and evaluate the civilization's accomplishments.

The attraction is that the player can switch strategic roles over time: ambitious state-builder, imperial hegemon, defender of a decaying empire, sponsor of rebellions, steward of surviving minors, liberator, economic developer. The player isn't locked into the original country for thousands of years.

## 3. Civilization remains the persistent identity; countries are the runs

**Core distinction to preserve:**

- **Civilization** = the player's enduring identity, cultural continuity, Legacy, research/cultural development, and long-term goal. A civilization survives the loss of any one state.
- **Country/tag** = the current political project or **run**. It may rise to imperial power, fragment, be conquered, or simply cease to be the player's main focus.
- **World** = continuous, not reset between runs. Previous empires leave behind cities, infrastructure, institutions, technologies, wealth, borders, cultural influence, rival powers, and historical consequences.

A later run can inherit the benefits and problems created by earlier ones. The remnants of your own former empire could even become the chief rival of your next country. A failed rebellion could be a setback for a country while still advancing the civilization's longer-term plan.

The user explicitly recognizes that moving between civilizations and countries could confuse players, but thinks the recurring country-run structure may make the distinction worthwhile and fun.

## 4. How Legacy actually works — crucial clarification

The user clarified an important existing/proposed rule that changes the strategic calculus:

> **Half the Legacy a country generates is held in that country and only released on its collapse.** The other half is available before collapse.

Thus **collapse is not meant to mint a large amount of entirely new Legacy**. It primarily **releases Legacy that was already earned and locked up**. Ending an empire early is a liquidity/reinvestment decision, not a mechanism for conjuring additional score by repeatedly killing countries.

Consequences:

- Large, accomplished empires are desirable because they can generate **much more total Legacy** than minor states.
- Continuing an empire can produce more Legacy over time, but delays access to its locked half and may require increasing investment as it enters crisis.
- Allowing a relatively **suboptimal first empire to collapse early** may unlock enough Legacy to found a significantly stronger second empire *sooner*. This could be optimal even though a longer first reign would have generated more Legacy by itself.
- A much larger, more successful second empire could then survive several cycles and generate a huge pool of Legacy.
- The key choice is **continue earning with the existing country vs. cash out locked Legacy and reinvest into a potentially better country**.

**Important distinction:** A normal empire's lifespan is roughly **2–4 secular cycles**, per the user. The first example is unusually short-lived **because the player chooses not to invest in preserving it**, not because empires generally must collapse after a cycle or two. An unusually successful, long-lived empire should remain possible.

### Different campaign build strategies (MtG analogy)

The user compares this to **Magic: The Gathering deck builds** with different power timings:

- **Early-game focus:** Prioritize quick Legacy access and fast initial momentum, perhaps tolerating or accelerating an earlier collapse to fund the next project.
- **Mid-game focus:** Use an initial empire to accumulate a respectable Legacy reserve, then reinvest for a major second-run power spike.
- **Late-game focus:** Accept a slower or weaker opening in exchange for much larger, longer-term payoffs from powerful, sustained later empires and/or modern development.

These are analogies, **not finalized formal classes**. Ideally multiple timing strategies are viable. The system should not accidentally make either constantly recycling tiny disposable states or preserving every state indefinitely the universally optimal strategy.

**Not yet settled:** Exact Legacy accounting across multiple countries, whether Lifetime Legacy differs from spendable Legacy for scoring, what happens to a country's reserved Legacy on conquest vs fragmentation vs other endings, and the precise cost/effect of investing it in a new run. Do not assume these are already specified.

## 5. Founding / entering a new run

The initial suggestion was to **pick or found a country** at the start of a run, often through a breakaway movement or rebellion, then invest accumulated **Legacy and/or Civilizational Will** to obtain a powerful founding moment. A new country would begin with **high cohesion** and an opportunity for rapid growth or conquest.

Possible entry situations mentioned in discussion:

- Existing small or medium-sized country at campaign start.
- A newly founded state in an unclaimed region containing the civilization's pops.
- Breakaway, revolt, or successor country after an empire's decline.
- Existing independent minor strengthened for future reconquest.
- Other opportunities arising naturally from conquest, fragmentation, or foreign occupation.

New-run preparation could involve **cultural adjustments**, access to **partially diffused technology**, a **cohesion boost**, and investment of Legacy/CW. The specifics and restrictions remain open.

**Balance issue:** Higher founding cohesion can represent revolutionary enthusiasm and political unity, but should not magically erase real demographic/economic pressures, eliminate elite overproduction, or replace destroyed infrastructure. Otherwise players might be able to bypass the whole secular-cycle simulation.

## 6. Player agency is the biggest design fork

This is likely the most significant departure from the original design and the most consequential for implementation.

**Old assumption:** Countries are broadly AI-autonomous. A civilization-level player sponsors them and spends CW to influence priorities, force reforms, provoke rebellions, influence wars, etc. The player acts more like a god or spirit guiding countries.

**Possible new assumption:** When the player is actively undertaking a *country run*, the player has **substantially more direct control over that country**, closer to a traditional Paradox grand-strategy game. They should be able to deliberately attempt conquest and implement a political strategy rather than merely ask an AI to pursue it. Direct control need not entail manually operating every subsystem or abandoning autonomous economics/institutions.

A useful **suggestion made during discussion, not a settled decision**:

- **During a country run:** Exercise ordinary political authority directly (within the country's actual institutional, economic, and political constraints).
- **Outside / between country runs:** Exercise indirect civilizational influence through CW, Legacy, sponsorship, rebellions, and other long-horizon interventions.
- **CW:** Potentially reserved for extraordinary interventions outside normal state authority or for overriding political resistance, rather than charging CW for every ordinary action of the current country.

However, it is **not yet decided** whether the player takes full direct control, directs an autonomous AI much more forcefully, or uses a hybrid. This needs explicit discussion before implementation changes.

Also undecided: Can the player **voluntarily leave** a country that is still viable? If so, it presumably continues autonomously, but that was an assistant suggestion rather than a confirmed rule. Equally, can the player switch between concurrently existing countries at will, only at major succession moments, or subject to costs and restrictions?

## 7. Secular cycles and collapse remain essential

Secular cycles should be the endogenous mechanism that produces changing conditions:

- **Prosperity:** Opportunity, growth, greater capacity for expansion, relatively easier empire-building.
- **Strain:** Population pressure, elite overproduction, rising demands and costs, diminishing returns, increasing internal political tension.
- **Fracture:** Instability, civil wars, rebellions, declining capacity, foreign vulnerability, fragmentation, conquest, and successor-state opportunities.

These are **emergent conditions, not a mandatory scripted timer or predetermined stage sequence**. A country may recover, persist through 2–4 or more cycles, collapse early through mismanagement, or be unexpectedly conquered.

One pedagogical advantage: a first-time player who builds a smallish first empire and then allows its collapse can learn through play that **the country is temporary, but the civilization survives; collapse may be an opportunity**. Making an early cash-out strategically sensible teaches the central premise without forcing an arbitrary defeat.

The simulation is still important, but the proposed priority changes: its job is to produce **interesting strategic opportunities and consequences**, not to reproduce history for its own sake. Historical plausibility is desirable; player engagement comes first.

## 8. What should keep runs varied?

The risk is that every run degenerates into “spawn high-cohesion country, conquer neighbors, collapse, repeat.” Variation should come from **different starting positions, technologies, institutions, demographic situations, foreign pressures, and player goals**, rather than only numeric upgrades.

Examples discussed: frontier expansion, uprising in a rich imperial heartland, inheriting a damaged but developed successor state, colonial independence, reunification of fragmented territories, surviving as an oppressed civilization, or transitioning from military to commercial/economic success. The world and historical era create materially different strategic puzzles.

Potential downtime must be considered. Foreign domination and waiting for demographic/elite conditions to improve can be interesting if players have purposeful actions (support minors, sponsor uprisings, reshape culture, develop capacity, manage diplomacy, etc.), but **idle waiting should not dominate the experience**. High-speed time advancement may help when the world provides few worthwhile decisions.

## 9. Why this may be more compelling than the original god-game emphasis

- Repeats the strongest part of conventional 4X/grand strategy: building a viable state into a major power.
- Solves part of the “won too early, now what?” problem by encouraging additional country runs within one continuous civilizational campaign.
- Makes defeat, collapse, and loss of territory meaningful **transitions**, not necessarily game-over states.
- Supports changing strategic styles over 3,000 years: expansion, management, subversion, liberation, culture/technology, industrial growth, prosperity.
- Can turn the **consequences of earlier player successes into challenges for later runs**.
- Gives an immediate mechanical reason to care about the civilization–country distinction.
- Creates a more legible player-driven **emergent historical narrative**.

The central aspiration, as summarized in discussion: **The goal isn't simply to build the greatest empire; it's to build the greatest civilization through a succession of political projects and empires.**

## 10. Questions CC should help resolve before work proceeds

**Design questions (unresolved):**

1. **Control:** How directly does the player command the active country? Which systems remain autonomous? What is the precise continuing role of CW and country sponsorship?
2. **Run lifecycle:** What formally starts/ends a run? Can one voluntarily exit, abandon, switch back, or manage multiple countries? How are civil wars, conquest, and continuing remnant states treated?
3. **Founding costs/bonuses:** Exactly what do Legacy and CW purchase at a run's start? How is initial cohesion set, and how does it interact with underlying social conditions?
4. **Legacy and scoring:** How is the 50% immediate / 50% locked Legacy tracked? When is it unlocked? What happens to reserves during conquest, fragmentation, or mere relinquishment? Does spending Legacy affect final score?
5. **Country AI:** How does control change when a country is currently played versus left autonomous? How do prior player-built states behave after handoff?
6. **Civ identity:** How does the player interact with countries containing their people but not led by them, conquered territories, multicultural empires, and scattered independent minors?
7. **Rhythm:** How frequent should political-project transitions be? How do early cash-outs compete with long-term empire maintenance without one strategy becoming dominant?
8. **Quiet periods and modernity:** What meaningful actions remain when no strong country exists, or when the player chooses economic development instead of conquest?
9. **UX/onboarding:** How is the civilization-level layer distinguished visibly from the active-country layer? How does the introductory early collapse teach without forcing the same story for everyone?
10. **Scope:** How much of the old simulation/god-game architecture can remain? What must be redesigned, and what could be tested first with minimal implementation?

## 11. What I want from CC right now

**Please treat this as a proposed direction, not a request to immediately rewrite the game.** The current implementation/prototypes have been built according to the older country-autonomy/god-game model. I am still deciding whether to pivot.

Please:

1. **Compare** this proposed loop against the existing *Rota Fortunae: Civilizations* design and whatever the codebase currently actually implements.
2. Identify which existing systems, data structures, and work remain **compatible and useful** (e.g., civilizations vs countries, secular cycles, demographics, economy, technology, cultural progression, rebellions, AI) versus which ones **assume the old agency/control model**.
3. Identify **architectural blockers, expensive revisions, UX changes, and design dependencies** created by the pivot. Be specific about what would actually need to change, and what would not.
4. Evaluate the gameplay trade-offs and possible **hybrid** designs (more direct country control without throwing away the simulation or civilization-level gameplay).
5. Recommend a **small playable proof of concept** that could test whether multiple country runs in one persistent world are genuinely fun *before* making broad irreversible changes.
6. Highlight missing design decisions and give grounded recommendations; **do not silently choose mechanics that are still open questions, and do not implement a redesign unless asked.**

**Bottom line:** I'm exploring whether Rota Fortunae should be a **grand-strategy roguelite powered by a historical simulation**, rather than primarily a **historical god-game with roguelite elements**. The question is how far to go toward direct country-level agency, while preserving the rise-and-fall simulation and long-term civilizational identity that make the concept distinctive.
