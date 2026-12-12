# Moon Engine — phantom rolling-start fix (new session prompt)

You are continuing Moon Engine work. GT4 phantom opponents do not behave like normal AI cars.

## READ FIRST — in this order
1. `/home/or/moonengine/AGENTS.md` — the evidence law. Pixels or it didn't happen.
2. `/home/or/moonengine/docs/phantom-rolling-start-research-2026-11-13.md` — how GT4 itself starts a field.
3. Old Hermes session: `@session:default/20261113_114705_40695853` — search it for "phantom rolling start". It contains the full investigation, the failed attempts, and the trace format.
4. Repo: `/home/or/moonengine`, current HEAD `b50bcad`.

## THE BUG — verified live on Baki, 2026-11-14
- **Rolling start:** the six phantoms appear in the position table with staggered distances, but they are **statically spawned** — they do not roll like the official opponents. They look parked on the grid while the officials drive off.
- **Standing start:** earlier reported broken (only 2 extra opponents, some off-track). Verify it is still correct; do not regress it.
- Known from yesterday's session:
  - All phantoms sharing one grid slot was already fixed — `race_run.c:426` now writes `official + i`.
  - Phantoms are **hand-placed**; the game's own start routine is never called.
  - The headless `--drive` harness pins the whole field at exactly 22.28 m/s, so it **cannot** prove pace. Do not use it as pace evidence.

## TASK
Make the phantoms "already rolling" exactly like normal opponents, by letting the game do it:
- Give every phantom its own grid slot (`official + i`).
- Call the guest's own start routine, session method `0xF0` → `race_start_at()` (`session.c:1031`, dispatch at `session.c:1176-1177`), once per phantom, with its own slot and guest scratch pointers.
- Then verify the phantom AI actually produces throttle and speed from frame 0, comparable to the officials.
- Remove or bypass the hand-placement path that only copies geometry and never sets the spawn state (start kind, timed-start state, pace).

Do not special-case phantoms into a static pose. If the game's routine cannot be called that way, prove why with a file:line measurement and report the wall.

## CONSTRAINTS
- Do **not** change standing-start behaviour.
- Do **not** break officials or the player.
- Test on Cortex first; deploy to Baki only after it passes there.
- Evidence required: trace lines + a live screenshot crop. State explicitly what you did not verify.

## WHERE TO LOOK
- `src/core/physics/race_run.c` — phantom spawn ~380-460, placement ~2600-2672, `phantom_hold_start` ~2674.
- `src/core/physics/session.c` — `race_start_at` 1031, method `0xF0` dispatch 1176.
- Trace: `MOON_PHANTOM_POS_TRACE=1` prints `phantom place:` and `pos table:` lines.

## TEST ON BAKI
- Build, deploy to `C:\MoonEngine`, then run scheduled task `moon_phantoms2` (it runs `C:\MoonEngine\start-phantoms.bat`).
- Log: `C:\MoonEngine\phantom-play.log` — trace plus `EXIT=` line.
- Run BOTH tests: **standing start** and **rolling start**.
- Report, for each phantom and for the officials: speed at t=0 and t=+2 s, and AI throttle.

## DONE WHEN
- Rolling start: all six phantoms are moving before the line at the field's speed, with AI throttle comparable to officials — not parked.
- Standing start: unchanged, all six on the road.
- Live screenshot + trace attached, with one line naming what was not verified.
