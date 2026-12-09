---
name: add-store
description: Add authoritative simulation state to Rota Fortunae (a new store, or a field on an existing one). Use before putting any new per-location or per-country data in World.
---

# Add a store or a field

First ask whether it is **authoritative**. If it can be rebuilt from other state (a total, an
index, a palette), it is derived: compute it in a query, or keep it beside `cycle_ledger` as
unhashed derived state. Each fact has one authoritative array (AGENTS #5).

## A field on an existing store

1. Declare it, then add it to the store's field list (`for_each_field`, or `for_each_slot_field`
   for `CountryStore`) with its starting value. The `static_assert(sizeof(...))` under the struct
   fails until you do. Bump its count.
2. Use a `Fixed64` or an integer, never a float (AGENTS #1). Index by ID; never use an unordered
   container whose order reaches state (AGENTS #2).
3. That's all. `initialize`, `clear` and `feed_hash` read the list, and the wiring test perturbs
   every listed field.

## A new store

Copy the shape of [src/economy/location_economy.h](../../../src/economy/location_economy.h) and
its `.cpp`: struct-of-arrays, one `for_each_field` list, and `initialize`/`clear`/`feed_hash`
driven by it, with the `sizeof` assert. Then wire it in **every** place (AGENTS #3):

- a member of `World` in [src/core/world.h](../../../src/core/world.h);
- `World::clear` and, for per-location data, `World::load_map`'s initialize calls, in
  [src/core/world.cpp](../../../src/core/world.cpp). Per-country data grows when a country slot is
  created, so follow `CountryState`;
- per-location data also in `build_grid` in [tests/test_world.h](../../../tests/test_world.h),
  which sizes the stores for the tests without `load_map`. If you miss it, the tests index past
  the end;
- `state_hash` in `world.cpp`;
- `test_hash_covers_every_field` in [tests/wiring_test.cpp](../../../tests/wiring_test.cpp), with
  one `each_field_moves_hash` line. `test_clear_equals_fresh` then covers `clear` for free.
- If the store promises something between ticks (sums, ranges, ownership agreeing with an index),
  check it in [src/core/invariants.cpp](../../../src/core/invariants.cpp). The checked harness runs
  invariants every year.

Writes come from a system called by `TimeProgression` or from a command handler (see the
`add-command` skill). Reads go out through `src/queries/`.

## Verify

- Hashing a new store changes `state_hash` even when the sim behaves the same, so `check.py fast`
  will report the baseline moved. Confirm that the **metrics** lines are identical, then run
  `py tools/check.py baseline` and say in the commit that only the hashes moved. If the metrics
  moved too, the store changed behaviour; find out why before you re-record.
- `py tools/check.py full` before calling it done.
