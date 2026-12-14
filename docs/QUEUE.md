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
| 1 | **Frame cost of 72 phantoms on real hardware**, then a full race to the flag (results, prize, points) | the field cap is now 12 shards = 72 phantoms, measured to run and draw; nobody has measured it at 60 fps | `docs/R15-phantom-ceiling.md` |
| 2 | **AI texture polish**: passes 11->16 with contacts/pass 7.0->6.0; next is off-track cost of a mistake and B5 late braking | contacts are the "fast cars hitting slow cars" worry | `docs/R15-ai-texture-2026-12-14.md` |
| 3 | **Phantoms in GT Mode career events**: prepared events take `field_size = d.cars`; phantoms only exist in Arcade/Free Run | the captain plays the career | `race_game.c:1790` |
| 4 | **B5 late braking into a gap** (the last texture row); E2 mistakes are built and measured | completes the texture row set | `docs/R15-ai-texture-2026-12-14.md` |
| 5 | **Phantom championship rows** (six 16-byte rows at `context+0x30..0x8F`) | needs the captain's call on the save format | `docs/PHANTOM-STATE-2026-12-13.md` |
| 6 | `launcher_tests` (undefined `moon_http_get`, `launcher_update_newer`) | pre-existing red test | dish written |
| 7 | Mali load/store unblock (re-pin the pixel reference) | Android perf | `dish_mali2` |
| 8 | Android: Vulkan-only in settings + setup, GLES silent fallback; Vulkan capability probe | mobile | recipes written |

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
