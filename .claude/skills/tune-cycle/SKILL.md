---
name: tune-cycle
description: Diagnose or retune Rota Fortunae's secular cycle, factions or civil wars with the cycle harness. Use when a trajectory looks wrong, a phase is too long or short, or a knob needs changing.
---

# Tune the secular cycle

Read [docs/SECULAR_CYCLES.md](../../../docs/SECULAR_CYCLES.md) first. It holds the target shapes,
the causal rules and the three regimes every change is read in. The baseline in
`tools/check_baseline.json` records what the sim does. It is not a target.

## Diagnose before changing anything

1. Run the current sim in all three regimes:
   `py tools/cycle_harness/cycle.py run base`, then the same with `--no-crises` and `--peaceful`
   (name the runs apart). Each one takes about twenty seconds.
2. `py tools/cycle_harness/cycle.py summary base` shows the shape and every population and elite
   flow by phase. Find the flow that produces the wrong trajectory.
3. `trace base --seed S --country C --start Y --end Y2` follows one country year by year.
   `stuck base` lists long fractures to trace.
4. Use a test intervention (`--hold-radicalism`, `--start-density`, `--growth`, `--grievance`) to
   isolate one rule.

## Change a rule or a knob

- Fix the **update rule** that produces the wrong trajectory. Never redefine a phase or a
  threshold, and never add a clamp, a bleed or a reset to hide it (AGENTS "slop"). If the fix
  departs from the dev's intent in SECULAR_CYCLES.md, say so plainly.
- Try a knob without editing the source: `cycle.py run try1 KNOB=VALUE ...`, then
  `compare base try1`. `cycle.py knobs` lists every knob. A knob is any one-line column-0
  `const Fixed64` in the cycle, civil-war or faction source, so a new tunable constant must be
  written that way to be reachable.
- `py tools/mutate_knobs.py KNOB ...` reports whether `check.py` would notice a change to those
  knobs. A knob that nothing notices is dead or unreached.
- Compare every candidate in **all three** regimes, on several seeds. A change that only works on
  one seed isn't working.

## Land it

- Put the chosen values in the source, then run `py tools/check.py baseline`. It prints how the
  metrics moved in each mode. Put that in the commit message.
- Run the playtest runner on a few seeds (AGENTS "Verifying"), then `py tools/check.py full`.
- If SECULAR_CYCLES.md now says something false, rewrite that text rather than appending to it.
