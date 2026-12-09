# Rota Fortunae: Factions, Domestic Politics & Rebellions

> Source: a design brief, committed 2026-12-06, after note 07. Factions, exhaustion, government
> response and rebellion. Its intent lives in [`../SECULAR_CYCLES.md`](../SECULAR_CYCLES.md), which
> wins where they differ.

**Status:** Proposed design and staged implementation brief  
**Repository:** https://github.com/Strategy-Gamer/rota-fortunae  
**Predecessor:** `rota_fortunae_satisfaction_radicalism_design.md`  
**Scope:** Introduce a persistent domestic political system, then use it as the foundation for political violence, rebellions, civil wars and secession.

## 1. Starting point

The Satisfaction/Security/Radicalism revision has largely succeeded. According to the latest development discussion, population momentum has made secular cycles substantially more robust. Population peaks late in Strain, elite overproduction peaks early in Fracture, population falls by approximately 30% in the representative simulation, and the elite population swings by approximately 3.5×. Adjustments to elite satisfaction and recovery allow overproduction to clear in both violent and nonviolent scenarios tested so far. These figures describe observed prototype behavior, not fixed balance targets for every civilization.

One remaining concern is that the temporary country-wide Radicalism value spends much of the crisis near 100%. Political exhaustion may help generate intermittent rather than continuous disorder, but it should be developed in conjunction with factions instead of further elaborating the temporary country-level placeholder.

The next step is to introduce factions. The existing secular-cycle model should be treated as a working foundation, not something to replace wholesale. Factions should determine the **political expression of structural pressures**, not become the only mechanism by which those pressures can resolve.

The repository and latest simulation results have not been independently inspected for this brief. Before implementation, verify the current code, definitions, update order, and baseline test results. In particular, preserve the recently successful population momentum and elite satisfaction adjustments.

### Design objectives

- Represent an active body politic even during Prosperity, including ordinary political pressure and peaceful reform.
- Generate concrete demands from cultural values, economic conditions, elite competition, laws, institutions and local circumstances.
- Allow political pressure to influence autonomous country decisions, even when concessions are strategically or economically undesirable in the long run.
- Distinguish dissatisfaction, support for a political objective, willingness to use extraordinary measures, actual violence, and rebellion.
- Produce intermittent waves of political conflict within longer secular crises.
- Generate the political and territorial composition of civil wars and secessions from existing society and institutions.
- Support the civilization-level gameplay: players can influence countries and potentially support factions or successor regimes using Civilizational Will (CW).

### Constraints

No individual characters, faction leaders, personal opinion networks, simulated households, permanent political parties, or elaborate underground organization systems are required. Avoid introducing independent resources such as faction treasuries, organization points or political influence stocks unless testing demonstrates a concrete need.

Not every faction should become a rebel movement, and not every secular crisis should become a civil war. Conversely, permanent equilibrium in Prosperity or Strain is not the intended baseline for Rota Fortunae. Favorable conditions can prolong or mitigate secular phases. Adverse conditions can produce prolonged Depression/Intercycle with intermittent disorder and failed reconsolidation. A static equilibrium at low Security is not in itself a satisfactory representation of an intercycle.

## 2. Conceptual separation

| Concept | Meaning | Scope |
|---|---|---|
| Satisfaction | How satisfied people are with society at large and its direction | Existing population/location model; retain current commoner and elite behavior |
| Faction support | How many people prioritize a concrete political objective | Local, class-specific; aggregated nationally |
| Radicalism | How willing supporters are to pursue that objective through extraordinary or disruptive means | Persistent, faction-specific |
| Exhaustion | Aversion to renewed political violence resulting from previous conflict | Proposed persistent population-level memory; see §6 |
| Activity | What a faction is currently doing | Faction |
| Political strength | Ability to pressure institutions or force a change | Derived from support and existing political arrangements |
| Legitimacy | Recognition of the government's right to govern | Existing country system |
| Resilience | Ability of the state to withstand a challenge to its authority | Existing country system |
| Security | Actual safety of life and economic activity | Existing location system |
| Control | Effective administrative authority of the state | Existing location system |

Satisfaction is not approval of every government action. A broadly satisfied population may support protests against a discriminatory law or a political scandal, without experiencing a secular crisis. A deeply dissatisfied society may remain politically quiet because it lacks effective political movements, has recently experienced violence, or accepts the legitimacy of its government.

## 3. What a faction is

A faction is a country-level political interest organized around a **concrete aim**. It need not be a formal organization. The same abstraction should be applicable to Roman aristocratic factions, medieval baronial coalitions, religious movements, and modern reform movements.

A faction exists when there is a meaningful constituency for its aim. It may accumulate support, influence decisions, radicalize, lose support, be satisfied, or disappear without ever rebelling.

### 3.1 Faction information

The following are conceptual fields or derived outputs, not prescribed source-code structures.

| Property | Role |
|---|---|
| Country | Political arena in which the faction operates |
| Aim type | Generic category of demand |
| Aim target | Specific law, institution, subject, territory, or desired policy where applicable |
| Commoner support | Local support and national aggregate |
| Elite support | Local support and national aggregate |
| Radicalism | Persistent current value and a derived target |
| Activity | Advocacy, Protest, Violence, or Rebellion |
| Aligned subjects | Existing political institutions that support the faction; later milestone |

Political strength should initially be derived rather than stored as another independent mutable value. A faction's existence should be distinct from participation in a rebel coalition or an active war.

### 3.2 Aim types and targets

Use reusable aim types with a concrete target. In particular, **Enact Law** and **Enact Institution** should be generic types, not separate faction classes for every individual policy. Restrict Immigration and Expand Labor Rights are examples of law/institution demands where those mechanics exist.

Candidate aim types (not a finalized list):

| Aim type | Example | Potential constituency or driver |
|---|---|---|
| Enact Law | Restrict Immigration; expand labor rights | Wage pressure, cultural values, current law |
| Enact Institution | Professional bureaucracy | Administrative needs, elite ambitions, cultural values |
| Change Government | Establish a republic | Government incompatibility, legitimacy, political grievances |
| Expand Elite Positions | Increase state patronage or employment | Elite overproduction |
| Change Taxation | Reduce commoner taxes | Tax burden, material hardship |
| Land Reform | Redistribute land | Land scarcity, inequality, dissatisfied commoners and counter-elites |
| Expand Territory | Acquire a neighboring region | Militarism, land scarcity, elite opportunities |
| Change State Expenditure | Expand military expenditure | Military interests, elite competition |
| Increase Autonomy | Greater autonomy for a specified subject | Regional elite interests, low loyalty |
| Centralization | Integrate a specified subject | Central elites, administrative objectives |
| Independence | Independence of a region or civilization | Low loyalty, identity, political and cultural grievances |
| Restore Country | Reestablish a former polity | Existing cores/claims, historical identity, regional support |

Some candidates may be redundant with Enact Law/Institution once the actual government system is inspected. Do not implement unsupported policy or diplomatic systems solely to provide more faction types. Start with a small set of meaningful, existing or testable aims, ideally including an elite-driven demand, a commoner-driven demand, and a specific reform demand.

Each aim definition needs conditions for eligibility, reasons for commoners/elites to support it, specific grievances that can radicalize supporters, a way to determine whether the demand is fulfilled, and eventually compatibility with other aims. Aims should be actionable through existing country mechanics where possible. Do not generate contradictory duplicates of an identical country/aim/target combination.

## 4. Faction support

### 4.1 Support formation and change

Support should primarily answer whether a population finds an aim desirable. It can be influenced by cultural values, population pressure, wages, elite opportunities, taxation, existing laws and other relevant conditions. General Satisfaction may influence the degree of political engagement, but should not substitute for evaluating whether the specific aim is attractive.

For example, commoners might support Land Reform because of land scarcity and inequality, while elites support Expand Elite Positions because of competition for state and local opportunities. A contented population may still support a reform that aligns with its cultural values.

Support originates locally for commoners and elites and is aggregated to the country level. Use existing population groupings and civilizational identities where relevant; do not create individual people or duplicate pop objects. For separatist and regional demands, ensure the affected population is identifiable rather than treating the entire country as an equally eligible constituency.

Whether support is recalculated immediately or moves gradually toward a target is not fully settled. **Proposed initial approach:** persistent support moving toward a target, so political alignments have some continuity, but can respond to changing circumstances. A derived-support prototype is acceptable if it is simpler to establish and subsequently compare. Avoid allowing support inertia alone to keep fulfilled or invalid demands active indefinitely.

### 4.2 Exclusive versus overlapping support

People can plausibly sympathize with multiple objectives. For the first implementation, the recommended simplification is **exclusive active participation**, with an unaligned remainder. This models the primary political cause a person is actively supporting rather than their entire set of beliefs.

Illustrative distribution in a location with 1,000 elites:

| Alignment | Elite population |
|---|---:|
| Unaligned | 450 |
| Expand Elite Positions | 300 |
| Lower Taxation | 150 |
| Land Reform | 100 |

Under exclusive participation, factions compete over a finite population. Their supporters can be combined into coalitions without double-counting the same people. Prosperous societies can contain largely unaligned populations; structural crises can increase active political participation.

For each class and location, total active participation cannot exceed the available population. Support changes, migration, deaths, promotions and demotions must not leave impossible supporter counts. National percentages should be calculated from actual population-weighted support, not the arithmetic mean of location percentages.

An alternative is overlapping sympathy with exclusive commitment at the point of rebellion. That is more expressive but requires additional support accounting. Treat exclusivity as a provisional implementation choice, not a permanently settled design requirement.

### 4.3 Support versus radicalism

A faction with considerable support can remain peaceful. A faction with little support can be very radical yet pose little threat to the government. These must not be conflated.

| Circumstance | Support for Land Reform | Radicalism of Land Reform |
|---|---|---|
| Land scarcity | Increases appeal | May increase grievance |
| Egalitarian cultural values | May increase appeal | Circumstantial |
| High Commoner Satisfaction | Support can persist | Reduces structural radicalization |
| Recent political violence | Demand can remain attractive | Exhaustion can reduce willingness to escalate |
| Land reform fulfilled | Declines or resolves | Declines or resolves |

## 5. Radicalism and faction activity

### 5.1 Faction Radicalism

Radicalism should remain a persistent value moving toward a derived target. Its target can draw on structural grievances (Satisfaction and existing elite pressures), faction-specific grievances (unfulfilled demands, discriminatory laws, specific political events), and political circumstances (Legitimacy, concessions, exhaustion, etc.).

Use the relevant supporters and classes when evaluating structural grievances. A commoner reform movement should not automatically radicalize because all elites are dissatisfied, unless its own supporters or relevant political conditions justify that response.

High Satisfaction should normally make the structural contribution small. Issue-specific grievances may still raise Radicalism enough to cause protest, and exceptionally more severe activity, even in an otherwise healthy society. The precise weighting and response rates are tuning decisions.

Legitimacy should influence willingness to challenge the government; Resilience should primarily influence whether that challenge can escalate into rebellion. Avoid inadvertently applying the same suppressive factor several times through correlated derived values.

### 5.2 Activity levels

| Activity | Meaning | Intended effects |
|---|---|---|
| Advocacy | Ordinary political pressure | Influences country decisions; no inherent Security penalty |
| Protest | Demonstrations, petitions, strikes, civil disobedience | Greater political pressure and possible economic disruption; not automatically severe insecurity |
| Violence | Riots, clashes, sporadic attacks, low-level insurgency | Damages local Security and potentially Control |
| Rebellion | Organized armed challenge to state authority | Territorial defection, civil war, secession or related outcomes |

`Violence` / `Political Violence` is the current working term for the third level. Insurgency is narrower than the intended umbrella category.

A faction does not need to pass through every level sequentially. A succession crisis could cause an elite coalition to rebel suddenly, while a prolonged protest movement might never become violent. Activity should also be able to de-escalate without the underlying faction disappearing.

Radicalism primarily determines the willingness to undertake disruptive action. The **scale** of that action should depend on participation and local circumstances. An extremely radical faction representing 0.5% of the population might cause limited violence, but it should not be capable of devastating an entire country solely because its Radicalism is near 100%.

Rebellion additionally requires sufficient strength relative to the state's ability to resist it. High Resilience may prevent rebellions without preventing protests or low-level violence. Very large popular movements may revolt without substantial elite support, but should generally be weaker and less capable of taking territory than comparable elite-backed movements.

Apply political effects geographically according to local participation and activity where possible. Preserve Security's other consumers and recovery behavior. Do not reintroduce a direct rule by which dissatisfaction alone inevitably destroys Security.

### 5.3 Political influence versus revolutionary power

Elites should be disproportionately important to political and revolutionary outcomes. Existing government laws/institutions may alter the relative weight of elites and commoners in ordinary politics. However, formal political influence need not equal the ability to revolt: disenfranchised commoners may still form a substantial armed challenge.

Initially both can be derived from the same local and national support figures, with appropriate weights for the outcome being evaluated. Separate simulation systems are unnecessary unless playtesting demonstrates a need.

## 6. Exhaustion and shorter political cycles

The SRI-inspired design goal is that populations can become averse to renewed political violence **without becoming satisfied with society or abandoning their political demands**. This should allow outbreaks of violence separated by relatively quiet periods within a longer Fracture (father-son cycles).

Exhaustion is not an extra satisfaction penalty. It is a memory of the costs of political conflict that reduces willingness to radicalize. It should grow in response to actual exposure to political violence and war, and gradually decay as the experience loses influence. Protest and advocacy need not create comparable exhaustion merely because a faction is politically active.

Two approaches were discussed:

| Approach | Advantages | Drawbacks |
|---|---|---|
| Faction-level exhaustion | Small state footprint; easy to associate with activity | Can reset when a faction dissolves, changes its aim or loses its supporters |
| Population-level exhaustion | Persists across faction changes, regime changes and regional conflict; supports geographic variation | Requires a small amount of additional local state and aggregation |

**Proposed first approach:** one exhaustion value for each relevant commoner/elite grouping at the location level, or the closest existing population grouping. Derive the effective exhaustion of a faction from the people supporting it. This avoids tracking individual radicals, moderates and naïves, and avoids having separate faction exhaustion and population exhaustion simultaneously.

A complete SRI compartment model is deferred. A slow-decaying exhaustion value is a simplification inspired by its behavior, not a claim of mathematical equivalence.

Desired sequence:

1. Structural dissatisfaction drives radicalization.
2. Factions engage in violence or rebellion.
3. Affected populations become exhausted; radicalization declines or activity subsides.
4. A period of relative calm follows even if demands and structural grievances persist.
5. Exhaustion decays. If grievances remain unresolved, radicalization and conflict may return.
6. If the structural crisis resolves, improved Satisfaction reduces the basis for renewed radicalization.

Exhaustion should not magically heal Security, remove faction demands, or force peace in an active war. It primarily affects willingness to sustain or renew political mobilization. Actual war termination remains subject to the warfare and political outcome mechanics.

## 7. Protecting the secular cycle during integration

This is the most sensitive integration issue. The current peaceful-cycle behavior depends in part on Radicalism feeding back into Commoner Satisfaction. Simply replacing country-wide Radicalism with the maximum or mean of faction Radicalism can change the strength and timing of that feedback enough to reintroduce equilibrium traps.

Exhaustion introduces a second risk: if it suppresses faction Radicalism and therefore improves Satisfaction too quickly, population growth may resume before elite overproduction clears. Conversely, using the maximum Radicalism of any faction could make a tiny extremist movement depress national fertility disproportionately.

### 7.1 Transition options

| Approach | Implications |
|---|---|
| Maximum faction Radicalism | Easy but insensitive to prevalence; generally avoid |
| Population/support-weighted Radicalism | Represents how widespread radicalization is; must account for unaligned population and class weights |
| Retain the temporary country Radicalism as structural propensity during development | Protects working demographic feedback while faction behavior is validated independently |

**Recommended staged approach:** initially retain the working country-wide structural Radicalism calculation. Use new faction Radicalism/activity for political pressure and, once validated, political Security effects. Keep the old structural value available for its established Satisfaction feedback during transition. This is a temporary compatibility measure, not a decision to permanently maintain two unrelated Radicalism systems.

Do not apply both the old political Security penalty and the new faction-driven penalty to the same disorder. Trace all current consumers and replace each deliberately. Distinguish diagnostics for structural propensity, active faction radicalization, and actual political activity.

Once faction support and exhaustion are working, test whether a normalized aggregate of faction Radicalism can replace the old structural value entirely. For exclusive participation, an aggregate can be based on each faction's radicalism weighted by the number of relevant supporters, divided by the relevant total population including unaligned people. The exact weighting, calibration, and whether commoners and elites need distinct aggregates remain open. Such an aggregate will not necessarily have the same magnitude or dynamics as the existing placeholder.

If direct replacement causes secular-cycle failures, investigate the failed feedback before retuning unrelated economic or demographic systems. It may be necessary to retain a structural propensity distinct from active mobilization, or to revise the feedback deliberately. Do not silently change the meaning of Satisfaction or remove population momentum.

### 7.2 Intended trajectories

| Period | Satisfaction | Active Radicalism | Exhaustion |
|---|---|---|---|
| Late Strain | Falling | Rising | Low |
| First conflict | Low | High | Rising |
| Relative calm | Low | Lower | High |
| Renewed disorder | Low | Rising | Falling |
| Further conflict | Low | High | Rising |
| Structural recovery | Rising | Falling | Variable |

This pattern is possible, not a scripted sequence. A peaceful Fracture may resolve without reaching the conflict rows. A prolonged intercycle may experience many such waves without successful reconsolidation.

## 8. Government and player response

Factions should matter before they rebel. Their aims and political strength should influence autonomous country priorities and decisions, through mechanisms already used for policy, spending, expansion and reforms.

For example, frustrated elites may pressure a fiscally strained government to create additional elite opportunities or expand its military. Conceding may alleviate immediate elite dissatisfaction while increasing the state's financial burden. A commoner land reform movement may simultaneously demand changes that the elites oppose.

The initial government response need only support a small number of observable outcomes: fulfill a demand using an existing action, decline or defer it, and observe the effect on support and radicalism. More sophisticated compromise or repression can be added when the underlying mechanics exist. Avoid building a full negotiation simulator.

A fulfilled demand should cease to be an active unfulfilled grievance. Its resolution should not indiscriminately remove broader dissatisfaction or all other factions. Opposing constituencies may react to an enacted reform through the ordinary faction system.

Eventually, CW can allow the civilization player to influence a government's response or support an emerging movement. Existing intervention and sponsorship rules should be respected. A faction's existence does not mean the player directly controls it. Supporting a successor polity instead of preserving an existing empire is an intended strategic possibility, not something this first pass needs to implement in full.

## 9. Administrative regions and subject participation

Administrative regions may become an actual subject type, providing a political abstraction analogous to vassals without introducing individual characters. This is a later milestone; if subject systems are incomplete, do not invent them merely to finish initial faction formation.

Two levels of participation are relevant:

- **Population participation:** Local commoner and elite support for an aim.
- **Institutional participation:** A subject or regional administration aligns with a faction as a territorial political entity.

The principal proposed driver of an administrative region's alignment is elite support in its administrative capital. Existing autonomy, Control, and subject status may modify whether the administration can act on those preferences. The precise threshold and whether an administration can join more than one ordinary faction are open decisions.

Institutional defection is importantly different from popular uprising: an administrative region may bring its governed territory into a rebellion even when many local inhabitants do not support it. Decentralization can thus improve the governability of a large empire while creating politically meaningful units that can defect or become independent when the center weakens.

Neutrality or withholding cooperation during a civil war is a promising extension, especially for fragmentation, but is not a requirement for initial subject alignment.

## 10. Rebellions, coalitions and territorial outcomes

This section defines the intended direction for later milestones, not finalized rebellion algorithms.

### 10.1 Rebel coalitions

A faction is not inherently a rebel movement. Once it becomes sufficiently radical and capable of contesting state authority, it may initiate or participate in a rebellion. Compatible factions can rebel together even if their motivations differ.

Example: Expand Elite Positions, drawing primarily on excess elites, and Land Reform, drawing on dissatisfied commoners and some elites, may cooperate against the incumbent government. The former can provide political leverage and the latter substantial popular participation.

Prefer simple, explicit aim incompatibilities where needed. Centralizing a specific subject and granting that same subject independence are incompatible. Mere absence of a conflict does not mean every faction must join a rebellion; willingness to escalate and sufficient commitment still matter. Check compatibility across the coalition as a whole and avoid double-counting support.

The coalition carries the demands of its participating factions. If it wins, ordinary faction mechanics may subsequently represent disagreements over unfulfilled promises. Avoid simulating revolutionary infighting separately until necessary.

### 10.2 Which territories revolt?

Two primary sources of rebel territory are intended:

1. **Institutional defection:** An aligned subject/administrative region defects with its governed territory. This produces coherent civil-war geography even when individual locations differ politically.
2. **Local uprising:** Other locations join based on actual local rebel support, elite influence, radicalism/activity, and government Control. Large popular uprisings can occur without elite backing, but should face greater difficulty establishing authority.

Adjacency to existing rebel territory may help otherwise plausible uprisings succeed, producing geographic clustering without requiring every rebellion to be contiguous. Do not arbitrarily select a fixed share of the country to rebel regardless of local politics. Nor should low Control alone make a location join a faction it does not support.

A location that sympathizes with a faction but fails to revolt may remain government-controlled while experiencing protests or violence. Initial rebel borders need not determine all future allegiances: later defections, military changes and political collapse may change the territorial situation. Keep the first territorial algorithm simple and defer dynamic wartime switching if needed.

### 10.3 Other outcomes

The existing design includes coups, peaceful secession and fragmentation. These should eventually integrate with faction objectives and subject alignment instead of being entirely determined by general dissatisfaction or a loyalty threshold.

- A coup may occur when the opposition possesses decisive political power in the capital; former regime supporters elsewhere may contest the new government.
- A secessionist faction seeks to leave the country rather than necessarily replace its government. Weak effective authority may permit peaceful separation.
- Collapsing regional administrations may become autonomous or sovereign without every successor fighting a conventional civil war.

Exact thresholds, rebel country creation, government succession, claims, peace outcomes, army/navy allocation and military defection rules require separate design and review against the actual warfare implementation. Military strength should eventually distinguish existing forces that defect from new forces mobilized by the rebels. Do not assume popular support grants an equivalent percentage of the existing state military.

## 11. Implementation milestones

Use existing project conventions, simulation harnesses and data structures. Before editing, record baseline behavior and trace the current Satisfaction, Radicalism, Security, Control, Legitimacy, Resilience, demographic and elite population dependencies. Do not treat all eight milestones as one indivisible change.

| Milestone | Scope | Acceptance gate |
|---|---|---|
| 0. Baseline | Inspect current code and record reproducible secular-cycle scenarios | Working peaceful and violent baselines; document current feedback consumers and any existing failures |
| 1. Faction formation | Implement concrete aims, eligibility, lifecycle, local commoner/elite support and national aggregates | Distinct viable factions emerge for understandable reasons; invalid/fulfilled aims resolve appropriately |
| 2. Political competition | Participation accounting, unaligned remainder, target support and changing circumstances | No double-counted population under chosen accounting; support responds to conditions and does not jump or persist nonsensically |
| 3. Radicalism | Faction-specific current values, targets and grievance drivers | Strong peaceful factions and smaller radical factions coexist; healthy societies can experience issue-specific protests |
| 4. Activity | Advocacy, Protest, Violence and local effects; rebellion eligibility may be diagnostic only | Political effects scale with actual support and occur in relevant locations; no automatic nationwide Security collapse from a small faction |
| 5. Exhaustion | Introduce and test population or faction memory; verify secular-cycle integration | Repeated conflict can be interrupted by calm without erasing grievances or preventing elite clearance |
| 6. Government response | Minimal AI response to actionable demands using existing country systems | Factions influence decisions peacefully; concessions can resolve demands and produce meaningful trade-offs |
| 7. Subject participation | Administrative regions/subjects align with factions | Institutional alignment follows regional circumstances; localized and region-wide participation are distinct |
| 8. Rebellions | Compatible coalitions, territorial transfer, civil war and secession integration | Plausible initial rebel territory and political objectives; coherent integration with existing country and war mechanics |

Milestones 1–5 are the recommended initial political simulation pass. Milestone 6 can follow once political activity behaves sensibly. Milestones 7–8 require existing subject and warfare capabilities, or a separately approved implementation design. The staged scope is intended to keep testing failures attributable to individual changes.

## 12. Testing plan

Use controlled scenarios with deterministic seeds if randomness is present. Compare against milestone 0 and repeat existing robustness tests after milestones 3–5 and after changes to the Satisfaction feedback. Prefer simple controlled maps/populations before relying on full-world simulations.

### 12.1 Formation, support and activity tests

| Test | Setup | Expected behavior |
|---|---|---|
| Prosperous body politic | High Satisfaction, stable economy, eligible reform demand | Factions can exist and exert pressure without automatically radicalizing |
| Elite competition | Increase elite overproduction while holding commoner conditions comparatively stable | Elite-oriented faction attracts primarily elite support |
| Popular immiseration | Reduce commoner material conditions while maintaining a distinct actionable demand | Relevant commoner faction gains support/radicalism; unrelated demands do not all become equally attractive |
| Cultural differentiation | Equivalent material conditions, differing relevant cultural values | Support differs for culturally meaningful aims |
| Political controversy | High Satisfaction with strong issue-specific grievance | Relevant faction can protest; no necessary secular crisis or major Security loss |
| Exclusive participation | Several appealing aims in the same location, followed by population/mobility changes | Total participation stays within each eligible population; unaligned remainder is valid |
| Fulfilled/invalid demand | Enact the requested law or remove its eligibility | Faction resolves appropriately; supporters can realign; other dissatisfaction persists |
| Tiny radical faction | Very high Radicalism, minimal support | Limited disruption; not an automatic nationwide rebellion |
| Powerful moderate faction | Large elite or popular support, low Radicalism | Significant political influence without inevitable violence |
| Resilient state | Hold high Resilience with a large radical faction | Protest or violence remains possible; rebellion is harder to trigger |
| Geographic concentration | Same national support, concentrated vs dispersed locally | Local Security effects differ according to distribution rather than identical nationwide damage |

### 12.2 Exhaustion and secular-cycle regression tests

| Test | Setup | Expected behavior |
|---|---|---|
| Unresolved grievance | Persistent low Satisfaction and demand; allow violence | Exhaustion eventually suppresses active radicalization; renewed activity is possible after exhaustion decays |
| Exhaustion persistence | Change or dissolve a faction after local conflict | Population-based exhaustion survives faction turnover (if that approach is selected) |
| Uneven exposure | Two regions, one exposed to conflict and one largely unaffected | Affected region becomes less willing to renew violence; no necessary nationwide exhaustion |
| Peaceful agrarian cycle | Keep political violence/Security degradation disabled | Repeated cycles still resolve elite overproduction without requiring violence |
| Violent agrarian cycle | Enable normal political violence and existing crises | Cycles can produce severe political conflict without requiring continuously maximal active Radicalism |
| Industrial growth | Existing representative growing-economy scenario | Population pressure can decline relative to productive opportunities, allowing elite clearance without obligatory civil war |
| Postwar recovery | Rapid Security recovery following political violence | Demographic and elite recovery continue as appropriate; calm does not automatically end Fracture |
| Low demotion / reproduction sensitivity | Vary elite demotion, elite reproduction, turmoil and relevant existing parameters | Distinguish prolonged Fracture or genuine intercycle from unintended permanent equilibrium; compare to working pre-faction behavior |
| Long-run robustness | Multiple initial conditions and parameter variations over many centuries/millennia | No newly introduced permanent Prosperity/Strain equilibria or gradually damped cycles under representative conditions that previously cycled |

Do not require all scenarios to have identical cycle amplitude, duration, or casualty levels. Preserve the intended behavior and compare meaningful trends, including the ability of peaceful Fracture to clear overproduction.

### 12.3 Later coalition and rebellion tests

| Test | Setup | Expected behavior |
|---|---|---|
| Compatible coalition | Elite-position and land-reform factions both radical and capable of revolt | Coalition can form, with distinct demands and conserved supporter counts |
| Incompatible coalition | Opposing aims for the same territory/policy | Incompatible objectives are not silently combined |
| Administrative defection | Strong elite support in a regional capital, mixed support elsewhere | Aligned administration can bring its governed territory into a revolt under suitable conditions |
| Local popular uprising | Strong commoner support, limited elite support, variable Control | A large movement can revolt, but territorial and military success reflects local constraints |
| High-support loyal stronghold | Strong faction sympathy but effective government Control | May remain government-controlled with political disruption rather than automatically switching ownership |
| Low-Control uninvolved location | Weak government authority but negligible support for the rebellion | Does not join solely because Control is low |
| Capital challenge | Decisive opposition influence in the capital | Coup or civil war behavior is consistent with the eventual capital/succession rules |
| Secession | Strong regional independence demand, very weak authority | Peaceful separation is possible where the eventual secession rules permit it |

## 13. Diagnostics and acceptance criteria

Provide sufficient diagnostics to understand why a faction exists, why it is attracting support, why it radicalizes, and why its activity changes. A minimal debug view or structured simulation output is sufficient; production UI is not necessary for the first simulation pass.

Record relevant time series for population pressure, population growth/momentum, wages, elite overproduction, elite births/deaths/promotions/demotions where available, commoner and elite Satisfaction, current and target structural Radicalism, faction support by class and location, faction current/target Radicalism, activity, exhaustion, Security, Control, Legitimacy and Resilience. Record actual contributions to Security and Satisfaction so old and new feedback effects can be distinguished.

Track whether the elite-opportunity deficit clears, the duration of net elite decline, the timing of population pressure recovery, and the timing/length of political waves. Observe both means and local extremes. Peak Radicalism alone is not a success metric.

For each milestone, report the code changes, new parameters, assumptions, tests run and omitted, baseline comparison, unintended equilibria or regressions, and decisions that need review. Keep numerical examples and proposed thresholds clearly distinguished from settled balance targets.

**First-pass acceptance:** Factions exist and compete for understandable political aims during both stable and unstable periods. Faction-specific grievances can produce protest independently of a secular crisis. Meaningful political activity scales with actual supporters and affects relevant locations. Exhaustion permits intermittent political conflict without erasing underlying dissatisfaction. The existing secular-cycle model continues to resolve peaceful and violent crises across representative scenarios. No characters or unnecessary independent political simulation systems are introduced.

## 14. Open decisions

The intended direction is established, but the following choices are provisional and should be reported rather than silently treated as final:

- Exclusive active participation versus overlapping sympathy; slowly changing support versus direct recalculation. Exclusive, persistent support is recommended for initial testing.
- Population-level versus faction-level exhaustion. Population-level exhaustion is the recommended simplification, but its cost and behavior need validation.
- The eventual replacement or retention of structural country Radicalism, and how to aggregate faction Radicalism without breaking secular cycles.
- Exact formulas, weights, response rates, thresholds, eligible aims, and activity naming.
- Subject status, alignment rules, coalition criteria, territorial selection, military allocation, coup/secession rules, and wartime political outcomes.
- The specific form of government/player interactions beyond minimal response to faction demands.

The overall design principle is that factions should be the persistent political expression of society, while rebellion is one possible escalation of that expression. The same framework should generate ordinary domestic politics, peaceful reform, political violence, and competing successor governments without requiring a character simulation or making every secular crisis a civil war.
