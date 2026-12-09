---
name: add-command
description: Add a player or debug command to Rota Fortunae (a new CMD_* that GDScript submits and C++ applies). Use whenever a change lets GDScript alter sim state.
---

# Add a command

GDScript describes a change; C++ applies it. There are no direct setters. Every step below has a
check behind it, so a missed one fails `check.py` rather than shipping.

1. **Row in `ROTA_COMMANDS`** ([src/core/command.h](../../../src/core/command.h)): `X(CMD_NAME, id,
   cmd_name, "field", ...)`. Take the next free ID **inside its domain's range** (the comments in the
   list). Never reuse, renumber or fill a reserved ID (AGENTS #4). Payload fields are integers; a
   fraction travels as `_milli`.
2. **Handler** in [src/core/command.cpp](../../../src/core/command.cpp):
   `bool cmd_name(World&, int actor_civ, const Args& args)`. Read fields with `args["field"]`, which
   is empty when absent, and validate every one here, at the boundary: range-check IDs and enums
   before you cast. Return `false` to refuse. Put the rule itself in the owning system's file and
   call it, and don't write stores inline. If the change is visible, set `render_dirty`.
3. **Contract:** run `py tools/check.py fast`. The contract step prints the exact line to append to
   [tools/contracts/contracts.txt](../../../tools/contracts/contracts.txt).
4. **Factory** `make_name(...)` in [project/Scripts/command.gd](../../../project/Scripts/command.gd),
   with the payload keys spelled exactly as in the row.
5. **Boot sample** in [project/Tools/boot_test.gd](../../../project/Tools/boot_test.gd)'s sample
   table: a call that the rules should accept on a fresh scenario. The boot test fails if a command
   has no sample, if a sample's keys differ from `describe_commands`, or if a submission is never
   resolved.
6. **UI** (if a player triggers it): submit through `Game`'s command bus, never by calling `SimWorld`
   from a panel.

## Verify

- `py tools/check.py fast`. A command that nothing submits leaves the baseline alone, so a moved
  hash means a handler or a system changed behaviour.
- `py tools/check.py full`, which boots the game headless and submits every command. Quote both
  summary lines.
- If the command changes the sim's trajectory when used, say how you exercised it (which seed,
  which year), because the baseline never submits it.
