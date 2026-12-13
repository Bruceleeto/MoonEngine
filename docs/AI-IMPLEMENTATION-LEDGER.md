# AI: attempt 1 vs attempt 2 - what is what (2026-12-13)

The captain's warning: this is the second time we are building this, do not mix the two. This file is the boundary.

## Attempt 1 (October) - the craft layer

- Code: `src/core/physics/ai_race_craft.c` (decisions: overtake, defend, abort, let-lapped-by, cruise, follow),
  `ai_decision.c` (awareness -> decision), the lane-switch steering helpers.
- Status: **live but lab-only** - `ai_race_craft.c:152` returns unless `gt4_race_run_ai_lab_drive()`; a second gate at
  `race_run.c:1607` blocks the write in normal races unless `MOON_AI_DRIVE_NORMAL=1`.
- The old four-mode ladder (`--ai-lab-all easy|medium|hard|ruthless`) is a mapping over behaviour rows. It was retired
  as a *product* feature and the picker was removed. The code stays for the lab.
- **Do not revive:** the profile-field difficulty rows (D3) and the "ruthless = more features" mapping.

## Attempt 2 (December) - the pace work

- Code: `src/core/physics/ai_pace.c` (dense 1 m minimum-time trace, `MOON_AI_PACE_FRAC`), probes in `ai.c`
  (`MOON_AI_PROF_SWEEP`, `MOON_AI_MISTAKE`), Track B pedals (`MOON_AI_DRIVE_PEDALS`, in progress).
- Everything from attempt 2 is env-gated and inert when unset.
- **What attempt 2 proved:** the target is not the lever (Track A is a no-op by construction), the profile fields are
  inert, mistakes as field nudges are fake. What survives is the plan table and the pedal controller.

## The rule for new work

1. Reuse `ai_pace.c` as the plan. Do not write a second trace.
2. Write pedals/steering in ONE place (Track B), never a third behaviour path.
3. Attempt 1 owns decisions (who to pass, whether to defend). Attempt 2 owns execution (how fast, how hard to brake).
   A dish may touch one or the other, never both in the same commit.
4. Any new probe must be env-gated, default off, and named `MOON_AI_*` so `git grep MOON_AI_` lists every experiment
   in the tree.
