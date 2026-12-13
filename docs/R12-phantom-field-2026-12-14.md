# R12 — where 12 phantoms stop, and making 18 cars run

Measured on Linux headless (`build-linux`, `MoonEngine` target). The field-size bisect and the fix are in
`src/core/physics/race_run.c`; the in-race HUD place is in `src/app/race_game_hud.inc`. Not touched:
`src/platform/sdl/video_gl.c`, `src/platform/sdl/vk_pipeline.cpp`.

## 1. Bisect, before the fix

Run shape: `MoonEngine <disc> --drive --race-course tsukuba --race-car s500_63 --no-config --window 960x720
--field-size N --shot fN.png --shot-delay 4`, hard cap `timeout -k 5 60`.

| field | phantoms | result | frame |
|---|---|---|---|
| 6 (control) | 0 | exit 0 | 877024 B |
| 8 | 2 | exit 0 | 872035 B |
| 10 | 4 | exit 0 | 925227 B |
| 12 | 6 | exit 0 | 931317 B |
| 13 | 7 | killed (no frame) | 0 B |
| 14 | 8 | killed (no frame) | 0 B |
| 16 | 10 | killed (no frame) | 0 B |
| 18 | 12 | killed (no frame) | 0 B |

Largest field that produces a frame: **12 cars (6 phantoms)**. First field that does not: **13 (7 phantoms)**;
everything from 7 phantoms up hangs the same way.

Where it stops (field 13/14/16/18): the last log line is always phantom index **5** —
`phantom start: i=5 slot=11 …` then `phantom line: i=5 …`. It never prints `i=6`. `gdb -p` on the live process
puts the **main thread in `gt4_car_init()`**, frame chain `gt4_car_init <- init_car <- gt4_race_run_open` — i.e.
it hangs while building the **7th phantom (index 6)**.

## 2. The named cause (measured)

The phantom conductor is a normal six-car guest conductor (`race_run.c:61`, `PHANTOM_COND_SIZE 0x10144`). Its car
blocks live at `CONDUCTOR_FIELD_CARS_U` (`0x6698`) and are `CAR_SIZE` (`0x10A0`) apart. Six of them end exactly at
`0xCA58`, which is the conductor's own non-car state: `CONDUCTOR_FIELD_UNK_CA58`, the course pointer
(`CONDUCTOR_FIELD_COURSE 0xCBD8`), the pair tables and the lines (`CONDUCTOR_FIELD_LINES 0xDA50`).

The build loop placed phantom `i` at `PHANTOM_COND + 0x6698 + i*CAR_SIZE` (`race_run.c`), so phantom **6** starts
at `0xCA58` and its 0x10A0-byte block overwrites the conductor's course pointer mid-`gt4_car_init`. The start
distance loop in `init.c:668-677` then spins on `course_length(cond)==0`:
`while (!(-len < s4)) s4 += len;` never exits. That is the hang, and it is why nothing past 12 cars could frame.

`MOON_MAX_PHANTOMS` (94) was never the limit; the single phantom conductor was.

## 3. Fix

Phantoms are now spread over **up to four unchanged six-car conductors ("shards")** instead of one:
shard 0 keeps the historic addresses; shards 1..3 are new blocks at `PHANTOM_EXTRA_BASE 0x1e80000`, stride
`0x20000`, each with its own cond + race + entries + world, below `PHYS_SCRATCH` (static-asserted). Each shard
holds ≤6 phantoms; its entry-record list points at the same global entry records, and the shared course grid is
extended once to `official + p` slots. Every `gt4_race_before_step/gt4_step/gt4_race_after_step`, clock copy,
sight scan and rival lookup now walks all shards; per-phantom code already used `r->phantom_car[i]`, so it is
unchanged. `p <= 6` is one shard, same addresses, same write order as before.

Capacity is `4 x 6 = 24` phantoms (field ≤ 30). A larger request is refused with a printed line
(`race: N phantoms requested, this build runs 24 (4 six-car conductors); field refused`) and a clean setup error,
never a hang and never a silent drop. Widening the conductor in place (the ReGPU shadow-array pattern) is the way
past 24; it is a separate, larger job.

The in-race HUD place (`race_game_hud.inc`) now reads the **merged classification** for the watched car when
phantoms exist (falling back to the guest's `CAR_FIELD_POSITION` otherwise). The guest order is six deep and can
never report P18; the merged order can.

## 4. Gate — Linux

- **Field 18 frames.** `--field-size 18 --shot` → frame, log `race: field_size=18 official=6 phantoms=12`,
  `phantom grid table: slots=6 -> 18`, and 12 `phantom start:` lines (`i=0..11`, shard 1's `i=11` included).
- **HUD reads 18th.** Idle player, field 18, 2 laps, `--shot --shot-delay 60`: the shot-time trace prints
  `hud rank: frame=4002 watched=0 rank=18 cars=6 field=18`, and the frame's Position box reads **18**
  (`shot18b.png`, crop `shot18b_rank.png`).
- **12-car physics unchanged.** Same config on the pre-fix binary and the post-fix binary, 40000 sim frames of
  `MOON_R10_TRACE`: `diff` of the per-frame 12-car trace is **empty (0 lines)** → identical lap pace.
- **Phantoms actually drive across shards.** Field 18 trace: phantom 11 goes `f=0 d=1474` → `f=999 d=1921` →
  `f=3000 lap=1 d=583` (a full lap), so shard 1 is stepped, not parked.
- **Capacity boundary.** Field 30 frames (`cap30.png`); field 31 exits 1 with the refusal line, no hang.

## 5. Not verified

- **Windows frame.** Not run here. `/home/or/moonengine/build-win` is stale and points at a
  `cmake/mingw-toolchain.cmake` that is not in this repo; `/mnt/ssd/vulcan4-win` builds a different checkout
  (`/home/or/vulcan4`). The Windows arm of the gate needs a configured Windows tree to measure.
- 18-car **lap pace** (only the 12-car pace was A/B'd; 18 was checked for motion and a frame, not medians).
- The captain's own route (launcher → GT Mode → race) and pixels beyond the headless `--drive` shot.
- `MOON_HUD_RANK_TRACE` is the env-gated trace added for this measurement; it is off in normal play.
