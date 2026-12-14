# The live queue (updated 2026-12-14, after R14c)

One list, so nothing gets lost. Status is honest: done / open / parked / blocked.

## Done since the last list

| work | commit |
|---|---|
| 18 cars run (12 phantoms) by sharding over four six-car conductors; capacity 24 phantoms, bigger fields refused with a line | `307dbed` |
| pre-race sheet is a viewport over the merged classification, slides continuously, incoming row pre-bound | `0ebdd96`, `1a60768`, `a3340be` |
| the old R9 top strip removed (the sheet carries the places now) | `1a60768` |
| the scroll mask sampled from the live rows every frame (it was captured before the disc laid the grid out) | `7568627` |
| one decision layer for both conductors, per car | `4c55b35` |
| prediction, alongside, continuous offset, pass-before-braking, one legal block | `ca49b1d`, `a399bf3` |
| difficulty 1-5 wired to officials and phantoms | `18bc668`, `d65292b` |
| Track B verdict: our pedals do not make the field faster | `b489bcb` |
| phantom identity: each phantom gets a real car's short name + colour | `gt4_race_run_set_entrant_identity`, `race_game.c:2151` |

## Open

| # | work | why it matters | where |
|---|---|---|---|
| 1 | **Bigger fields**: 24 phantoms is the current ceiling (four conductors). 50-100 is the moat | scale is the differentiator | R12 design, `race_run.c` sharding |
| 2 | **Phantoms in GT Mode career events**: prepared events take `field_size = d.cars`; phantoms only exist in Arcade/Free Run | the captain plays the career | `race_game.c:1790` |
| 3 | **AI texture**: slipstream (A5), crowding without contact (C3), late braking into a gap (B5) | contact quality in mixed fields | `docs/AI-FEATURE-QUEUE.md` |
| 4 | **Mistake rate (E2)** as deliberate slow-downs, never field nudges; aggression E1 is mode-based only | makes difficulty visible | ladder dish |
| 5 | **Minimap draws about nine markers with 18 cars** | small, visible | `race_hud` |
| 6 | **Phantom championship rows** (six 16-byte rows at `context+0x30..0x8F`) | needs the captain's call on the save format | `docs/PHANTOM-STATE-2026-12-13.md` |
| 7 | `launcher_tests` (undefined `moon_http_get`, `launcher_update_newer`) | pre-existing red test | dish written |
| 8 | Mali load/store unblock (re-pin the pixel reference) | Android perf | `dish_mali2` |
| 9 | Android: Vulkan-only in settings + setup, GLES silent fallback; Vulkan capability probe | mobile | recipes written |

## Known limitations, accepted

- The results board cannot scroll: its geometry is the disc's `common/result.strb`
  movie, so it is disc-drawn (`race_result.c:289`).
- The pre-race sheet holds six rows; the runtime seventh row exists only to make
  the scroll seamless, not to add a row to the disc page.

## Blocked

- Wall media pack rename (`badapple.bpack` -> `wall.bpack`) on Shiro and Baki: both offline.

## Rules for the queue

- One dish at a time, one fresh opencode session per dish, skill named in the prompt.
- Every dish ends with a measurement, a commit hash and what was not verified.
- The captain's word sets priority; nothing here is started twice.
