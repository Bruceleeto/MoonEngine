# Ours vs theirs: phantom opponents vs ReGPU's extended grid (2026-12-13)

Measured by reading both codebases. ReGPU's grid code is in the clone at `/tmp/regpu`
(`src/game/include/grid_ext.h`, `src/game/runtime/grid_ext.c`, and the override functions that call it).

## The two designs

| | ours (phantoms) | theirs (extended grid) |
|---|---|---|
| conductor | TWO. The game's own, untouched at six, plus a second one at `0x01D10000` | ONE. Extended in place |
| cars 7+ | a whole parallel simulation | shadow storage in the port's own static memory |
| per-car arrays of 6 | untouched, so they still hold six | `gt4_grid_slot(base, off, stride, i)` returns the game's element for i<6, the overflow copy for i>=6 |
| per-pair 6x6 tables | untouched | `gt4_grid_pair()` keeps an N x N copy keyed by offset |
| collision | phantom contact tracked on our side | `gt4_grid_planes()` (N-car planes) + `gt4_grid_item()` redirects collision items |
| subsystems that cannot scale | not addressed | `gt4_grid_hide()/gt4_grid_show()` make the conductor report 6 while e.g. the pit crew runs |
| HUD / results | six rows, no mapping | `gt4_grid_row(rank, player)`: the player takes the sixth row once past 6th |
| championships | not addressed | `gt4_champ_slots` + the 0x188-byte driver slots from +0x180 |

## The cost, in numbers

- **Theirs:** `grid_ext.c` is **166 lines**, plus **217 references** to those helpers across **122 recompiled
  functions** (of 1,173 override files in the repo). That is the whole feature.
- **Ours:** **464 lines** of phantom code in `race_run.c` (spawn, step, place, contact, hold-start) - and it still
  buys none of the classification, prize, points or HUD work.
- **Our own old estimate** for widening the conductor was **218 sites**. Their shipped feature touches **217**.
  The estimate was right; it was the conclusion ("too big, work around it") that was wrong.

## What each one actually delivers

**Theirs:** a real field. Cars 7+ collide, are seen by the AI, appear in results, and race in championships. Honest
caveats they publish themselves: replays keep the first eight cars, pit crews and B-spec show six, engine audio
only for the nearest six, and saving mid-championship with more than six is untested.

**Ours:** phantoms exist and drive, but they are second-class by construction - the game's own systems do not know
them, so every consumer (finish order, results, prize, points, HUD position) has to be taught about them in our
code, one at a time. That is exactly the wall we have been hitting for two months.

## Verdict

Their design is the correct one, and it is affordable: one small helper plus mechanical edits at the array
accesses. Ours was chosen because the site count looked fatal; the same count turned out to be a normal feature's
size.

**Recommendation:** keep the phantoms working as they are (they are useful for testing), but stop building the
merged classification layer on top of a second conductor. Instead, port the pattern: shadow storage for cars 7+,
accessor redirection in our recompiled functions, and `hide/show` for the subsystems that cannot scale. The first
measurement to make is how many array accesses in OUR recompiled core touch a six-deep per-car array - that number
decides the schedule, exactly as 218 decided theirs.
