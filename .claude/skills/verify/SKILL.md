---
name: verify
description: Verify a Rota Fortunae change before committing or reporting it done, and report the result honestly. Use at the end of any change to src/, project/ or tools/.
---

# Verify a change

1. **`py tools/check.py fast`** before every commit. Quote its last line verbatim. If it fails,
   fix the cause. Never edit a check, a threshold or the baseline to make it pass.
2. **The baseline.** A refactor must leave it alone. If the change is meant to alter behaviour,
   run `py tools/check.py baseline` and put the printed metric movement in the commit message. A
   hash that moves with identical metrics means state changed without behaviour changing, such as
   a newly hashed store. Say which it was.
3. **`py tools/check.py full`** before calling a feature done. It adds clang-tidy, the DLL build,
   runner determinism and parity with the harness, the GDScript parse check, the headless boot and
   MSVC's digests. If SCons cannot replace the DLL, the Godot editor holds it: tell the dev and
   **never** kill Godot. Never report numbers from a DLL that wasn't rebuilt; the playtest runner
   refuses a stale one.
4. **Behaviour, not just wiring** (sim changes): run the playtest runner on several seeds and read
   the trajectories. For cycle work, use the `tune-cycle` skill.
5. **Hit every layer** (AGENTS): say which of store, system, command, query, visibility and docs
   applied, and which you checked.

## Report

- What you ran, with the summary lines.
- What you saw: hashes unchanged, or how the metrics moved.
- What you did **not** check: UI, feel or pacing (tell the dev exactly what to look at), seeds you
  didn't run, or a `full` you couldn't finish and why.
- Anything else you noticed is broken: mention it, don't fix it in this change.
