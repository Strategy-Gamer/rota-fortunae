# Rota Fortunae: Satisfaction, Radicalism & Secular Cycles

> Source: a design brief, committed 2026-12-06. The revision that split Satisfaction, Radicalism and
> Security before factions existed. Its intent lives in [`../SECULAR_CYCLES.md`](../SECULAR_CYCLES.md),
> which wins where they differ.

**Status:** Prototype design / implementation brief  
**Scope:** Revise the existing secular-cycle feedback loop before implementing political factions, rebellions and civil wars.  
**Repository:** https://github.com/Strategy-Gamer/rota-fortunae

## 1. Background and problem

The existing secular-cycle simulation produces recurring periods of Prosperity, Strain and Fracture through interactions between population pressure, elite overproduction and unrest. The population pressure → wage compression / elite surplus → elite overproduction relationship works well and should be preserved.

The problem is the second half of the cycle. Unrest currently has to reach extreme levels to depress Security, suppress population growth, increase mortality and eventually bring population pressure down far enough that elites demote faster than they are produced. Security must remain depressed for a long time, because if population growth resumes too soon, wages fall again and elite overproduction stops resolving.

This creates several undesirable behaviors:

- Unrest tends to swing from nearly 0% to nearly 100% and back, even when a less violent crisis would be more appropriate.
- Security must recover unnaturally slowly because it serves as the main brake on demographic recovery, despite also representing the actual safety of people, capital and trade.
- Weakening unrest or removing its delayed response can cause the simulation to settle into a persistent equilibrium during Strain rather than producing a full cycle.
- The same model needs to work for industrial societies, where falling fertility, economic growth, immigration changes, elite demotion and political reforms may resolve a crisis without widespread civil war.

The goal is not to abolish equilibrium in every possible situation. It is to preserve the ability of structural pressures to generate repeated, emergent secular cycles under circumstances where they are expected, while allowing successful policy or favorable economic conditions to avert or moderate crises.

## 2. Design direction

Separate the long-term condition of society from its immediate political and physical instability.

| Variable | Meaning | Intended behavior |
|---|---|---|
| Satisfaction | How satisfied people are with society at large and the direction it is going | Slow-moving; carries the demographic and social inertia of secular cycles |
| Radicalism | Willingness to pursue political objectives through extraordinary or disruptive means | Persistent but more responsive than Satisfaction; moves toward a changing target |
| Security | How safe it actually is to live, work, invest and trade in a location | Responds to actual disorder and can recover independently of Satisfaction |
| Legitimacy | Recognition of the government's right to govern | Moderates political instability; can change following political events |
| Resilience | The country's ability to withstand political pressure without facing rebellion or collapse | Derived from the existing state variables; primarily matters for escalation into rebellion |

Satisfaction is **not** approval of a particular government, institution, law or political decision. A generally satisfied population can still oppose discriminatory laws, protest a scandal, or demand political reforms. Conversely, a deeply dissatisfied society can remain relatively peaceful and institutionally functional.

Illustrative combinations (not scripted states):

| Situation | Satisfaction | Radicalism | Security |
|---|---|---|---|
| Prosperous society | High | Low | High |
| Political scandal | High | Temporarily elevated | High |
| Mass reform movement | High or moderate | Elevated for the relevant cause | Generally high |
| Peaceful economic crisis | Low | Variable | High |
| Endemic political violence | Low | High | Depressed |
| Civil war | Low | High | Severely depressed in affected areas |
| Postwar recovery | Low but recovering | Temporarily suppressed | Recovering |

## 3. First-pass prototype

Do **not** implement factions yet. First establish that the revised secular cycles work with:

- Persistent, location-level Satisfaction.
- A single persistent, country-level Radicalism value as a temporary stand-in for eventual faction-level Radicalism.
- The existing population, economic, elite, Security, Legitimacy and Resilience systems, revised only where necessary to support the new relationships.

The country-level Radicalism placeholder is not intended to dictate the eventual faction data structure. Keep it easy to replace later. Do not introduce characters, political parties, individual leaders, new administrative-region mechanics, or a full insurgency simulation in this pass.

### 3.1 Satisfaction

Satisfaction is a stock that moves toward a target derived from current societal conditions. It should not be overwritten with the target each tick.

The target should draw on the existing structural drivers of unrest, especially popular material conditions, population pressure, wage conditions, elite overproduction and insecurity, insofar as these are already modeled. Inspect existing dependencies before choosing the precise inputs so that the same cause is not unintentionally counted multiple times.

Satisfaction should generally:

- Remain high during prosperous, stable periods.
- Decline as structural pressures accumulate during Strain.
- Remain low during early recovery, even when wages have begun to improve.
- Recover slowly enough that elite overproduction has time to clear.
- Eventually recover sufficiently for renewed population expansion.

Use tunable response rates. Different rates for deterioration and recovery are a candidate if needed, not a settled requirement. The critical requirement is sufficient lag; simply renaming Unrest or using its current inverse may not change the dynamics.

Satisfaction represents society at large, so particular political grievances should not automatically become lasting reductions in Satisfaction. A law or scandal can increase Radicalism directly. Severe or prolonged political events may still damage Satisfaction where they materially change the broader condition of society.

If the current code already tracks Elite Satisfaction separately, preserve its distinct political/economic role unless inspection establishes a clear reason to change it. The new general Satisfaction variable need not replace it. Do not assume class-specific general Satisfaction values are required for this prototype.

### 3.2 Population growth

Move the primary long-duration suppression of births from Security to Satisfaction.

Low Satisfaction should materially suppress births even when Security is high. Security should continue to affect demographic outcomes where actual insecurity plausibly affects mortality or fertility; the intention is to stop requiring sustained extreme insecurity for the secular cycle to work, not necessarily to remove every demographic effect of Security.

The important outcome is that, during recovery, population growth remains below growth in the economy's effective productive capacity / opportunities long enough for population pressure to fall and remain low. Absolute population decline may be necessary in a static agrarian economy but is not a requirement in a growing industrial economy.

Do not change the existing population pressure → wage/surplus distribution → elite mobility mechanism unless testing exposes a specific problem with it.

### 3.3 Radicalism

Radicalism is a persistent value that moves toward a target. For the initial prototype, derive a national target primarily from aggregated dissatisfaction (using a meaningful population-weighted aggregation consistent with the existing model), moderated by relevant existing political conditions.

- High Satisfaction should generally make structural Radicalism target near zero.
- Low Satisfaction increases the structural tendency toward Radicalism.
- Legitimacy should moderate political escalation, rather than instantly improving general Satisfaction.
- Radicalism should have its own response rate, generally faster than the long-term movement of Satisfaction.
- Event-specific shocks or grievances should be capable of lifting the Radicalism target even when Satisfaction is high. A minimal debug/test override is sufficient to test this before factions exist.

Keep the current value distinct from the target in diagnostics. A fixed or instantaneous relationship would lose the ability for political tension to build, subside or be temporarily suppressed independently of Satisfaction.

Recent rebellions may eventually suppress Radicalism or its growth through exhaustion, fear of renewed conflict and the disruption of political organization. This is a future integration point; a temporary test modifier can simulate it now. Do not raise Satisfaction automatically just because a rebellion has ended.

### 3.4 Security and activity levels

Security should be damaged by actual disorder, not directly and inevitably by dissatisfaction. Remove or revise the existing direct Unrest → Security relationship so that sufficiently severe Radicalism / political activity is responsible for the political contribution to declining Security.

The intended future faction activity spectrum is:

| Level | Meaning | Intended effects |
|---|---|---|
| Advocacy | Ordinary domestic political pressure | Influences decisions; no inherent Security penalty |
| Protest | Demonstrations, strikes, petitions, civil disobedience | Political and possibly economic disruption; no automatic severe Security penalty |
| Violence | Riots, political clashes, sporadic attacks, low-level insurgency | Damages Security and potentially Control where activity occurs |
| Rebellion | Organized armed challenge to the state | Territorial defection, civil war, secession or related outcomes |

**Terminology:** `Violence` or `Political Violence` is a working label for the third stage, since `Insurgency` is narrower than the intended umbrella of low-level political violence. Final naming is open.

For now, a simple threshold or graduated mapping from country Radicalism to Security pressure is sufficient to represent low-level violence. Do not implement full rebellions merely to test the new feedback loop. Avoid assuming the whole country experiences identical violence once a national threshold is crossed; where feasible, use existing local conditions or an easily replaceable local distribution rule. A uniform effect is acceptable for a controlled initial test if documented.

Resilience should primarily influence whether a faction can escalate into an actual rebellion. High Resilience need not prevent protest or low-level violence. Avoid using it to eliminate all dissatisfaction or all forms of political conflict. Do not require movements to pass through every activity level sequentially in the eventual system.

Security should recover at a rate consistent with the actual restoration of safety. It no longer needs to remain extremely low solely to delay demographic recovery. Preserve its existing roles in protecting productive activity, capital, trade and population where applicable.

## 4. Intended secular-cycle dynamics

```text
Population growth relative to economic opportunities
                    |
                    v
             Population Pressure
                    |
                    v
        Lower wages / greater elite surplus
                    |
                    v
            Elite Overproduction
                    |
                    v
           Declining Satisfaction
              /               \
             v                 v
     Suppressed births     Rising Radicalism
             |                 |
             |           If sufficiently severe
             |                 v
             |          Political Violence
             |                 |
             |                 v
             |          Declining Security
             |                 |
             |        Mortality, insecurity, etc.
             |                 |
             v                 v
        Reduced Population Pressure
                    |
                    v
        Rising wages / reduced elite surplus
                    |
                    v
         Elite demotion exceeds elite growth
                    |
                    v
       Gradual recovery of Satisfaction
                    |
                    v
             Renewed population growth
```

The diagram is simplified. Declining Security can also damage productive capacity, increase dissatisfaction and worsen population pressure; its net effect is not guaranteed to resolve the crisis. Those existing feedbacks should be preserved and monitored.

There are two possible paths toward demographic correction:

1. **Peaceful:** Low Satisfaction suppresses births. The economy can grow faster than the population, or population can contract in a sufficiently severe crisis. Higher wages and reduced elite surplus allow excess elites to demote.
2. **Violent:** Low Satisfaction generates Radicalism and eventually political violence. Insecurity, mortality, displacement and elite losses may accelerate correction, although destruction of economic capacity may initially make conditions worse.

Violence must no longer be a necessary condition for every cycle to resolve. Do not hardcode peaceful resolution to industrial societies or violent resolution to agrarian societies. The same system should allow different outcomes under different conditions.

### 4.1 Why delay matters

The crucial mechanical requirement is a period of demographic suppression that outlasts the economic conditions which originally caused it. If Satisfaction recovers immediately once wages improve, population pressure may rebound before excess elites have demoted. If Satisfaction never recovers sufficiently, the simulation can become trapped in a permanent depression.

A conceptual first-order update (not a prescribed formula):

```text
Satisfaction += response_rate * (SatisfactionTarget - Satisfaction)
Radicalism   += response_rate * (RadicalismTarget   - Radicalism)
```

Use the existing tick conventions, value ranges and smoothing utilities. This is intended to illustrate persistent values, not specify coefficients or demand linear response curves. Slow response by itself does not guarantee oscillation: the strength, shape and timing of the feedbacks still need testing.

No explicit phase-triggered birth suppression, forced Fracture events, periodic resets, or fixed secular-cycle timers should be introduced simply to make the graph oscillate. Prosperity, Strain and Fracture should remain descriptions of emergent conditions rather than commands to the simulation.

## 5. Future faction integration (design context only)

Factions will eventually give political dissatisfaction a concrete objective. They are not necessarily formal parties or inherently rebellious organizations; they are persistent political interests capable of exerting pressure even in stable times.

Intended features:

- Country-level factions with concrete aims, drawing support from a location's commoners and/or elites based on cultural values, current conditions and the appeal of the objective.
- Elite support contributes disproportionately to actual political and military power. Very large popular movements can revolt without substantial elite backing, but should generally be weaker.
- Faction-specific Radicalism replaces the broad prototype placeholder. Its target is influenced by societal Satisfaction, faction-specific grievances, and political circumstances. A generally satisfied society can still have a radical reform movement concerning a particular issue.
- `Enact Law` and `Enact Institution` are faction aim types, with the relevant law or institution as the target. Immigration restrictions and expanded labor rights are examples of specific demands, not necessarily separate hardcoded faction types.
- Compatible factions may join a common rebellion, such as frustrated elites demanding additional elite opportunities cooperating with a popular land reform movement. Avoid double-counting supporters when a coalition forms; the precise support accounting is deferred.
- Administrative regions may become a subject type and participate in factions. Elite support in their administrative capitals can influence whether the regional administration joins a movement or defects in a rebellion. Subject defection can produce geographically coherent civil wars without simulating characters.
- Resilience, political strength and local circumstances influence whether a movement can escalate to rebellion. Protest and low-level violence may still occur in resilient states.

Factions and reforms may ultimately offer additional ways to resolve structural pressure (e.g. reduced labor supply growth, changed wage distribution or increased elite demotion). However, the core secular-cycle model should not depend on a yet-unimplemented faction AI to function.

Deferred questions include exact faction data representation, support exclusivity, revolt thresholds, territorial selection, coalition formation, military defections, subject integration and postwar modifiers. Do not implement them in the current task.

## 6. Implementation approach

Before editing the code, trace the current implementation and establish a baseline. This document is a design specification, not a verified description of individual source files or formulas.

1. Locate current Unrest, population pressure, wage share, elite growth/demotion, Security, Legitimacy, Resilience and secular-cycle calculations. Identify persistent vs derived values, update order, tick cadence and all consumers of Unrest and Security.
2. Record baseline simulation results using the existing implementation and available test harnesses. Keep a reproducible scenario and seed if randomness is involved. Prefer existing debug/benchmark facilities to building a new testing framework.
3. Introduce persistent Satisfaction and its target. Replace Unrest's long-duration demographic role with Satisfaction, preserving the working economic and elite mobility relationships. Review other Unrest consumers individually; do not blindly substitute `1 - Satisfaction` everywhere.
4. Introduce persistent country Radicalism and its target. Route the political component of Security degradation through sufficiently severe Radicalism rather than directly through dissatisfaction. Preserve nonpolitical Security effects.
5. Allow Security to recover independently at a plausible rate. Check whether Legitimacy or Resilience calculations need semantic adjustments, particularly if they currently use Unrest as a proxy for actual political violence or state collapse.
6. Add diagnostics and scenario controls. Run the tests below in order, beginning with the isolated peaceful loop. Tune only after identifying which feedback fails; avoid changing several unrelated coefficients at once.
7. Update affected debug UI, labels, documentation and serialization/state initialization as applicable. Use existing project conventions for compatibility rather than assuming a particular migration policy. Check that every removed or renamed Unrest consumer has been deliberately addressed.

Implementation choices such as exact initial values, aggregation weights, response curves, thresholds and coefficient values should follow the existing code and be reported rather than treated as already approved design decisions.

## 7. Testing plan

### 7.1 Diagnostics

Record time series at the simulation's relevant update cadence. Use existing exports or graphs where practical. For the controlled test scenarios, track at least:

| Metric | Why it matters |
|---|---|
| Commoner population, total population and effective productive capacity/opportunities | Distinguishes absolute population change from relative demographic pressure |
| Births, deaths, net migration and net population growth | Identifies which demographic mechanism drives the correction |
| Population pressure | Shows the buildup, peak, undershoot and recovery |
| Wages or wage share and elite surplus | Verifies the structural redistribution mechanism |
| Elite population, elite opportunities and excess elites | Shows whether the underlying elite problem resolves |
| Gross elite formation, demotion, reproduction and mortality (where modeled) | Identifies why the elite population grows or shrinks |
| Satisfaction and Satisfaction target | Measures lag and recovery, not just the minimum value |
| Radicalism and Radicalism target | Separates political escalation from structural dissatisfaction |
| Security, Legitimacy, Resilience and Control | Checks whether political and physical conditions can diverge |
| Secular-cycle phase labels, if available | Useful for interpreting results; not a substitute for the underlying metrics |

For national aggregates, retain a location-level sample or min/max values if feasible. Averaging can hide local collapses, especially in multi-location scenarios.

### 7.2 Baseline and isolated tests

Run the current implementation first with the same starting populations, economic conditions, technology assumptions and seed used for the revised model. Where possible, use existing scenarios known to produce cycles. Run long enough to see several expected cycles (e.g. 600–1,000 years in a controlled agrarian scenario), not just the initial collapse from a deliberately stressed starting state. The duration is a suggested test horizon, not a gameplay target.

| Test | Setup | Desired result / failure to watch for |
|---|---|---|
| A. Peaceful secular cycle | Hold Security at a high, constant level (100% if consistent with existing ranges); disable political Security damage and armed conflict. Keep other structural dynamics intact. | Satisfaction alone allows population pressure to fall far enough, for long enough, to resolve excess elites and permit renewed expansion in at least a representative stressed scenario. Watch for permanent Strain, insufficient demographic undershoot or permanent depression. |
| B. Ordinary violent cycle | Restore normal Security dynamics and enable Radicalism-driven Security damage. Use the same baseline agrarian setup as A. | Traditional cycles remain possible, including severe instability. Compare the depth and length of crisis with A. Watch for self-reinforcing destruction or a requirement for Radicalism to reach its maximum every cycle. |
| C. Rapid Security recovery | Begin with low Satisfaction, substantial elite overproduction and depressed Security following a simulated conflict. Restore Security quickly without resetting Satisfaction. | Fertility remains suppressed and elite demotion can continue after safety returns. Watch for immediate demographic rebound or Satisfaction recovering purely because Security has improved. |
| D. Stable society / acute grievance | Start with high Satisfaction and healthy economic conditions. Inject a temporary, nonstructural Radicalism target shock, then remove it. | Visible protest or political pressure can emerge without lasting societal dissatisfaction, demographic crisis or inevitable Security collapse. Radicalism returns toward its previous target after the grievance resolves. |
| E. Resilient vs fragile state | Compare otherwise similar high- and low-Legitimacy/Resilience conditions with identical structural pressure. | Structural dissatisfaction can persist under either regime. Political escalation may differ without suppressing the demographic correction. Full rebellion thresholds are only a future test if not yet implemented. |
| F. Post-conflict exhaustion | Start with low Satisfaction and temporarily suppress Radicalism via a test modifier representing recent rebellion. | Security can improve and political violence decline while demographic suppression persists. If structural pressures are unresolved, Radicalism can rise again after the modifier expires. |

Run A first. If A cannot produce sufficient correction, increasing violence in B will conceal rather than resolve the core design problem. A peaceful cycle need not have the same duration or amplitude as a violent one, and not every parameter combination must oscillate.

### 7.3 Industrial and robustness tests

The existing economy may not yet support all industrial mechanisms. If so, use a clearly documented controlled productivity/opportunity-growth modifier or test harness scenario as a proxy, rather than implementing an entire industrial economy in this task.

| Test | Setup | Desired result / failure to watch for |
|---|---|---|
| G. Growing economy | Allow sustained growth in effective productive capacity, with minimal or no violence. Use a stressed starting condition. | Population pressure can decline and excess elites can clear even while total population continues to grow. Watch for mistaking nominal wealth growth for increased real opportunities. |
| H. Persistent policy change (optional) | If existing mechanics allow it, temporarily reduce migration growth or apply a persistent wage-distribution reform. | The structural crisis can be moderated or resolved through nonviolent channels. A successful intervention is allowed to avert a cycle rather than being overridden by a forced crisis. |
| I. Parameter sensitivity | Vary Satisfaction response rate, fertility effect and Radicalism response / Security coupling individually, then test combinations near the promising region. | Identify a reasonably robust parameter region rather than a single fragile set of tuned coefficients. |
| J. Different starting states | Vary initial population pressure, excess elites, Satisfaction, technology/productive capacity and political conditions. Include healthy and stressed starts. | Cycles arise from dynamics rather than a particular initialization. Healthy societies are not forced into immediate crisis. |
| K. Multi-location country | Compare the single-location or homogeneous test with a heterogeneous country containing wealthy cores and strained peripheral locations. | Local Satisfaction and demographic outcomes remain meaningful; national Radicalism does not produce inexplicable uniform local violence. |

If randomized, repeat representative cases with multiple seeds. In deterministic scenarios, varying initial states and parameters is more useful than repeating identical runs.

### 7.4 Primary success measures

The following are more informative than the maximum value of Unrest/Radicalism or the minimum value of Security:

- Minimum population pressure reached during Fracture.
- Duration of the interval in which net elite growth is negative and excess elites are being cleared.
- Whether the elite-opportunity deficit actually closes, or returns to a sustainable low level before population pressure rebounds.
- Lag between wage recovery and Satisfaction recovery; lag between Satisfaction recovery and renewed population pressure.
- Whether demographic recovery remains delayed when Security recovers early.
- Whether repeated cycles emerge without needing routine catastrophic violence or hardcoded phase transitions.

Where the current model does not have a single fixed population-pressure threshold for elite demotion, infer the relevant interval from actual net elite growth and the elite-opportunity deficit. Do not invent a universal threshold for the sake of testing.

### 7.5 Troubleshooting by observed behavior

| Symptom | Investigate first |
|---|---|
| System settles into permanent Strain | Strength and lag of the Satisfaction → fertility feedback; whether demographic suppression begins too early or responds too quickly to improving conditions |
| Pressure falls but elites do not clear | Net elite formation/demotion rates, wage response, elite opportunities and how long the low-pressure interval lasts |
| Population rebounds too soon | Satisfaction recovery speed, target composition, or insufficient fertility suppression at moderately low Satisfaction |
| Permanent depression | Whether Satisfaction has a viable recovery path and whether damaged productive capacity or elite pressure prevents recovery |
| Security still has to stay near zero | Remaining direct Unrest/Satisfaction → Security dependencies or overly weak independent demographic correction |
| Satisfied societies never protest | Missing independent grievance/event contribution to the Radicalism target |
| Every dissatisfied society becomes violent | Radicalism target mapping, response rates and the threshold between protest and actual violence |
| Civil disorder worsens population pressure | Loss of productive capacity exceeds demographic relief; check the existing Security/economy feedback rather than assuming more violence is the answer |

## 8. Deliverables and acceptance criteria for this pass

Produce a working prototype of the revised feedback loop, along with a short report containing:

- Which existing dependencies were preserved, removed or rerouted, including affected source files.
- New persistent/derived fields and tunable parameters, with a brief explanation of their purpose.
- Baseline versus revised time-series results for the primary feasible tests, preferably including a peaceful and a violent scenario.
- Evidence of whether population pressure stays low long enough for net elite growth to turn negative and excess elites to clear.
- Any equilibrium traps, non-resolving cycles, regressions, limitations of the current economy, or tests not run.
- Recommendations for further tuning before introducing factions.

**Acceptance:** The prototype demonstrates that structural crises can resolve without sustained severe insecurity, that Security can recover before the secular cycle has fully resolved, and that the existing violent-cycle behavior remains possible. A healthy political system can tolerate temporary controversy without automatically triggering a secular crisis. Exact cycle lengths, coefficients and final political activity thresholds remain subject to playtesting.

Do not expand this task into the full factions/rebellions feature. Once the underlying Satisfaction/Security/Radicalism model has been validated, it can serve as the foundation for concrete faction aims, local political support, subject defections and civil wars.
