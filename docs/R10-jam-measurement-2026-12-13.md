# R10 — the phantom field jam, measured (2026-12-13)

The recipe: measure the 12-car jam, then break it with spacing, not speed. This is the measurement,
the A/B of the allowed levers, and the honest gate verdict. No pixel or captain-route claim is made
here — this is the headless `--drive` harness only.

## Harness

`--drive` leaves the player's car with **no controller**, so in every earlier run it parked just
before the start/finish line and the whole field had to squeeze past a stationary car each lap. That
is an artifact, not the product. So all runs here set `MOON_RACE_BSPEC=1` (the player is driven by
the game's own B-spec AI) to get a moving field, and trace every car with a new measurement-only,
env-gated dump:

```bash
E="SDL_AUDIODRIVER=dummy MOON_RACE_BSPEC=1 MOON_RACE_LAPS=5 MOON_RACE_SPEED=30 \
   MOON_R10_TRACE=1 MOON_R10_FRAMES=36000 DISPLAY=:95 XDG_DATA_HOME=/tmp/r10b.xdg"
B="./build-linux/MoonEngine /mnt/ssd/gt4/gt4.iso --drive --race-course tsukuba \
   --race-car s500_63 --window 1280x720"
# 12-car natural field (forced same car, as R5c did):
env $E MOON_PHANTOM_CAR=s500_63   $B --field-size 12
# 12-car all-identical field:
env $E MOON_PHANTOM_CAR_ALL=s500_63 $B --field-size 12
# 6-car officials-only control:
env $E $B --field-size 6
```

`MOON_R10_TRACE` prints, per car per frame, `lap d spd thr g43 r51 t18 w44`. Following distance is
computed in `analyze.py` as the course-distance gap to the next car *ahead* in the same conductor.
Race window is `[300, finish]`, finish = first car reaching lap `N+1` (rolling start crosses once to
open lap 1); lap median is laps 2..4 (R5c's window). Every config is deterministic: the three
12-car natural runs gave byte-identical per-car medians (97.43 / 134.02 / 125.16 / 133.73 / 96.68).
Raw logs: `/mnt/ssd/tmp/opencode/r10/` (`base_nat_hw0.log`, `post_nat_{1,2,3}.log`,
`base_hom_hw0.log`, `post_hom.log`, `control6.log`).

"Lift" below is `thr < 0.05` while moving (`spd > 3`) **with a car within 40 m ahead** — i.e. a
traffic lift, not normal corner braking. `first<8` is the first frame within 8 m of the car ahead.

## 1–3. The natural 12-car field, baseline (disc behaviour, headway off)

| car | med lap 2–4 | <8 m % | traffic lifts | first <8 m |
|---|---|---|---|---|
| O0 | 93.15 | 11.2 | 3039 | 981 |
| O1 | 140.53 | 5.6 | 696 | 981 |
| O2 | 117.48 | 4.8 | 163 | 4210 |
| O3 | 92.67 | 19.7 | 804 | 2086 |
| O4 | 92.38 | 17.7 | 219 | 1614 |
| O5 | 90.02 | 40.0 | 523 | 981 |
| P0 | 89.42 | 0.0 | 0 | – |
| P1 | 106.50 | 30.6 | 1167 | 1039 |
| P2 | 105.50 | 8.2 | 84 | 983 |
| P3 | 104.72 | 39.8 | 871 | **864** |
| P4 | 105.68 | 25.2 | 1537 | **769** |
| P5 | 103.75 | 34.1 | 2283 | 1064 |

**Field median 104.23 s** (solo R5c = 90.38 s, +15.3 %). The jam starts at the back: **P4 first
touches <8 m at frame 769 (~13 s)**, then P3 (864), P2 (983), P1 (1039) — **position 11 of 12**, not
7 or 10, and it propagates forward through the phantom train. Officials first go <8 m around the
same time (O0/O1/O5 at 981) but their own conductor recovers.

The single most important number: **P0 (forced to the officials' car, `s500_63`) runs 89.42 s and 0 %
below 8 m**. So a phantom in an identical car does **not** self-jam. The 103–106 s phantom laps are
the *other* phantom cars' own pace (they are rated-near but distinct models), not a conductor jam.

## 4. Officials alone (6-car control)

| car | med lap 2–4 | <8 m % |
|---|---|---|
| O0 | 100.88 | 14.3 |
| O1 | 91.67 | 11.0 |
| O2 | 101.07 | 2.7 |
| O3 | 91.67 | 6.0 |
| O4 | 92.10 | 5.7 |
| O5 | 90.22 | 15.7 |

**Field median 91.88 s** — the officials' normal. Note O0 (B-spec player) and O2 are the slow ones
(~101 s); the rest sit on 90–92 s.

## The cause the measurement names

1. **Not the phantom conductor's pace.** With identical cars the phantom field runs 87–88 s and P0
   matches the solo official exactly. The 12-car "jam" of 104 s is the heterogeneous car pool, not a
   self-accelerating conductor.
2. **The officials get dragged by the sight bridge, not by the phantom conductor.** In the 12-car run
   O0 100.88→136.82 s and O2 101.07→110.11 s versus the 6-car control. That is `gt4_phantom_sight`
   (`race_run.c:243`) capping an official's target to a phantom's speed within 80 m. Fixing it means
   editing how the officials' conductor reads, which the recipe forbids.
3. **Single-line drafting.** All phantoms inherit line 6 from their source official; in a one-make
   train they run <8 m apart (16–59 % of frames) even when they are fast. That is the spacing-gate
   failure, and it is inherent to close one-make racing.

## The levers, A/B on one binary

- **Grid spacing (lever 1) — rejected.** `MOON_R10_GAP=33` (a 1.5 s headway at the 80 km/h start)
  made the natural field 104.23 → **141.62 s**. Wider grid spacing starts the fast phantoms further
  back and feeds them into the slow ones for longer. Default left at the disc's own gap.
- **Distance-keeping headway (lever 2) — partial.** `MOON_R10_HEADWAY=0.5` (≈10 m at 20 m/s, min
  8 m; it only ever *caps* the phantom's target) is the shipped change. In the all-identical harness
  it **fixes a real jam**: P4 goes **118.90 → 86.83 s** and the field median 93.75 → **89.07 s**
  (within 2 % of solo, −1.4 %), 0 contacts. In the natural field it moves the median 104.23 →
  **97.06 s** but only by reshuffling (P1/P5 improve, P2/P3/P4 worsen) — the mixed field is chaotic.
  `MOON_R10_HEADWAY=1.0` spaces the trailing phantoms but costs the natural field 7 % and still fails
  the front duel; `1.5` over-slows (116 s).

## Gate verdict — **FAIL** (reported as a result, not dressed up)

| gate | required | measured | verdict |
|---|---|---|---|
| below 8 m for >10 % of frames | none | natural 16–28 %; identical 10–84 % | **FAIL** |
| field lap median vs solo 90.38 s | ≤ 92.19 s | natural **97.06 s**; identical **89.07 s** | **FAIL (natural) / PASS (identical)** |
| officials' pace vs 6-car control | unchanged | O0 100.9→136.8, O2 101.1→110.1 | **FAIL** (sight bridge; officials' conductor, out of scope) |
| contacts | 0 | 0 | **PASS** |

Still jammed: (a) the natural field's slow distinct cars cap the median; (b) officials are dragged by
`gt4_phantom_sight`; (c) identical phantoms still duel within 8 m at the front (P0/P1), which no
allowed *phantom-only* headway removes without slowing the field past the 2 % band. The two causes
that would clear the gate — the officials' sight cap and the car pool — are outside the allowed
levers ("never touch the officials' conductor", "no dropping cars").

## Files

- `src/core/physics/race_run.c` — phantom-conductor headway (lever 2, default 0.5 s, env
  `MOON_R10_HEADWAY=0` restores the disc's 5 m); `MOON_R10_GAP` spacing A/B; `MOON_R10_TRACE` /
  `MOON_R10_FRAMES` per-frame dump (measurement only).
- `src/app/race_game.c` — `MOON_PHANTOM_CAR_ALL` test hook (force every phantom into one model).

## What this does NOT verify

- The captain's route (launcher → GT Mode → screen) and pixels — headless `--drive` only.
- A real driving player: the player here is B-spec (`MOON_RACE_BSPEC=1`); with no controller the
  player parks and blocks the line, which is a harness artifact.
- Why the officials' sight cap picks a phantom over a freely-ahead road (not separated here).
- A rated (non-forced) homogeneous field; only the forced same-car test is used for the pace gate.
