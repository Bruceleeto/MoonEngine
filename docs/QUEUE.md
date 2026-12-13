# The live queue (updated 2026-12-13)

One list, so nothing gets lost. Status is honest: running / queued / parked / blocked.

| # | work | status | where |
|---|---|---|---|
| 1 | Track B: our pedals vs the game's (decides whether the ladder is a controller) | RUNNING | `/tmp/dish_paceB.txt` |
| 2 | AI dish 1: prediction + alongside (A1, A2, A3, A4) | QUEUED, waits for #1 | `/tmp/dish_ai1.txt` |
| 3 | AI dish 2: clean racing (B2, B3, C1, C3, E3) | QUEUED behind #2 | `/tmp/dish_ai2.txt` |
| 4 | Phantom identity build (borrow spare disc identities: 24/30/24 exist) | READY - not queued | `/tmp/dish_phantom_build.txt` |
| 5 | Grid probe: one real 7th car in the conductor, count our six-deep arrays | READY - not queued | `/tmp/dish_grid_probe.txt` |
| 6 | Mali load/store unblock (re-pin the pixel reference, then compare) | READY - not queued | `/tmp/dish_mali2.txt` |
| 7 | Android: Vulkan only in settings + setup, GLES stays as silent fallback | RECIPE WRITTEN | `~/.hermes/recipes/moon-android-vulkan-only.txt` |
| 8 | Vulkan capability probe (what each device really supports) | RECIPE WRITTEN | `~/.hermes/recipes/moon-vk-version-probe.txt` |
| 9 | Per-car profile-field re-test (the only thing that could revive D3) | OPTIONAL, captain's call | one dish, one car from the pool |
| 10 | Wall media pack rename (`badapple.bpack` -> `wall.bpack`) on Shiro and Baki | BLOCKED: both machines offline | - |
| 11 | Phantoms rendered with real bodies (P4 - today they are invisible drivers) | QUEUED after #3 | `/tmp/dish_phantom_body.txt` |
| 12 | Difficulty as a product setting: vanilla/easy/medium/hard/ruthless in OPTIONS, officials + phantoms, one deliberate mistake kind | QUEUED after #11 | `/tmp/dish_difficulty_ladder.txt` |
| 13 | Fix `launcher_tests` (pre-existing undefined `moon_http_get`, `launcher_update_newer`) | QUEUED after #6 | `/tmp/dish_tests_fix.txt` |
| 14 | Phantom championship rows (save format: six 16-byte rows at `context+0x30..0x8F`) | PARKED - needs the captain's call on the save change | design in `docs/PHANTOM-STATE-2026-12-13.md` |

Execution order is run by two scripts, chained by PID: `~/.hermes/scripts/ai_dish_queue.sh` (AI dish 1, AI dish 2) then
`~/.hermes/scripts/master_queue.sh` (phantom identity, phantom body, difficulty, Mali, tests).

## Rules for the queue

- One dish at a time, one fresh opencode session per dish, skill named in the prompt.
- Every dish ends with a measurement, a commit hash and what was not verified.
- The captain's word sets priority; nothing here is started twice.
