# R5b — where the phantom loses the time (measured 2026-12-13)

Measurement only; no behaviour change. Same setup as the R5 gate:
`docs/R5-GATE-phantom-pace-2026-12-13.md` (normal race, `race.phantoms=1`, `race.field_size=12`,
Tsukuba, `MOON_PHANTOM_CAR=s500_63`, forced phantom = official slot 5's car, 5 laps). This run
reproduces that gate exactly, so the comparison is the same pair.

## Instrument

New env-gated probe, off by default, in `src/core/physics/race_run.c` (`MOON_PHANTOM_CMP_TRACE`):
one line per frame with the phantom's **source official** (`r->phantom_src[0]`) and the phantom side
by side — course distance, lap, speed, `OF(0x28)` target, `OF(0x34)` throttle, `OF(0x38)` brake,
`OF(0x1c)` line byte, `OF(0x1d)` section, `OF(0x1e)` state, `+0x18`/`+0x1b`, and `OF(0x30)` steer.
Tracing the *source* official matters: the old rank trace printed slot 0, which is a different tune
(redline 4500 vs the source's 10000).

```bash
T=<throwaway XDG with the real options.ini (race.phantoms=1 race.field_size=12)>
DISPLAY=:95 XDG_DATA_HOME="$T" SDL_AUDIODRIVER=dummy \
  MOON_RACE_LAPS=5 MOON_PHANTOM_CAR=s500_63 MOON_PHANTOM_CMP_TRACE=1 \
  ./build-linux/MoonEngine "/mnt/ssd/gt4/gt4.iso" \
  --drive --race-course tsukuba --race-car s500_63 --window 1280x720
```

Log: `/mnt/ssd/moon-work/r5b-20261213T101152Z/r5b.log` (53,551 frames, ~9 laps; process was stopped
by a 900 s timeout, so laps 1–5 are the race and are what is analysed). The first frame line confirms
the pair is the same car:

```
cmp id: OFF src=5 kind=0 red=10000 r1=-46.94 r2=46.94 r3=26.41 r4=17.18 |
        PH     kind=0 red=10000 r1=-46.94 r2=46.94 r3=26.41 r4=17.18
```

Lap times (s) reproduce the gate — official 95.4 / 90.7 / 90.1 / 92.6 vs gate 95.5 / 91.0 / 90.0 /
92.5; phantom 102.3 / 96.7 / 99.0 vs gate 104 / 96.5 / 99.5.

## Q1 — where the gap opens: section 25 exit onto the main straight (section 26)

Aligned by **course position** (not frame), earliest clean lap where both cars are on line 6 (lap 3).
First position where speeds differ by more than 1 m/s is **1290 m** (end of the section-25 corner):

| pos | OFF frame | OFF spd/thr/brk | OFF tgt | PH frame | PH spd/thr/brk | PH tgt | Δspd |
|---|---|---|---|---|---|---|---|
| 1280 | 15588 | 15.72 / 1.00 / 0.00 | 41.9 | 16675 | 14.82 / 1.00 / 0.00 | 78.9 | +0.90 |
| **1290** | **15610** | **15.97 / 1.00 / 0.00** | 41.9 | **16696** | **14.82 / 1.00 / 0.00** | 78.9 | **+1.15** |
| 1310 | 15680 | 16.82 / 1.00 / 0.00 | 41.9 | 16773 | 15.30 / 1.00 / 0.00 | 44.0 | +1.52 |
| 1320 | 15719 | 17.38 / **1.00** / 0.00 | 41.9 | 16819 | 13.55 / **0.00** / 0.00 | 44.0 | +3.83 |
| 1360 | 15853 | 19.07 / 1.00 / 0.00 | 41.9 | 17000 | 13.42 / 0.00 / 0.00 | 44.0 | +5.65 |
| 1400 | 15974 | 20.49 / 1.00 / 0.00 | 41.9 | 17171 | 15.85 / 1.00 / 0.00 | 44.0 | +4.64 |

Both cars are at full throttle (1.00) at 1290 m, so the deficit starts as a **corner-exit speed**
difference. From 1320 m the phantom **lifts** (`OF(0x34)` 0.00, brake 0.00) while the official stays
floored (1.00), and the gap widens to ~5 m/s and holds down the whole straight. Section label is 25
for both at 1290 m, 26 for both from 1310 m — same section, same line, different throttle.

Integrated time deficit (PH−OFF, 10 m bins) per section, lap 3 (whole-lap gap +9.37 s):

| section | span | PH−OFF time |
|---|---|---|
| 25 (corner) | ~1280 m | +0.11 s |
| **26 (straight)** | **~410 m** | **+4.75 s** |
| 27–30 | corner + run to line | +0.86 s |
| all others (0–24) | rest of lap | +3.65 s total |

Section 26 alone is over half the lap gap (lap 2 +1.58 s, lap 4 +12.19 s — lap 4 the phantom was at
full throttle but stuck at ~8.5 m/s, i.e. held by the phantom field).

## Q2 — are the pedals ever different at the same position *and* speed?

Yes, but a minority of the lap. Laps 2–5, 10 m bins where both cars are at the same position and
speed within 0.5 m/s (132 such bins):

| lap | same-speed bins | pedal differs (>0.05) | throttle | brake |
|---|---|---|---|---|
| 2 | 17 | 7 | 6 | 5 |
| 3 | 34 | 9 | 9 | 2 |
| 4 | 43 | 4 | 3 | 2 |
| 5 | 38 | 3 | 3 | 2 |
| **total** | **132** | **23 (17 %)** | 21 | 11 |

So the phantom's throttle/brake match the official in ~83 % of same-position/same-speed bins; the
mismatches are mostly the phantom lifting where the official holds throttle.

## Q3 — does the phantom's AI decision update at the same rate?

Yes. Per lap, transitions in the state byte `OF(0x1e)`, section, and target speed are the same order
for both (frames per lap ~5.4–5.9 k):

| lap | OFF st / line / sec / tgt | PH st / line / sec / tgt |
|---|---|---|
| 2 | 19 / 9 / 31 / 24 | 16 / 0 / 31 / 34 |
| 3 | 19 / 0 / 31 / 24 | 18 / 0 / 31 / 29 |
| 4 | 18 / 2 / 31 / 25 | 19 / 0 / 31 / 29 |

The AI is stepped **every frame for both** (`gt4_step` on each conductor once per frame); state and
section transitions match. The phantom is not stepped less often — the only field that never moves is
the line byte (below).

## Q4 — does the line byte or target speed differ on the same section?

- **Line byte `OF(0x1c)`:** identical on clean laps (both line 6, 0 diffs on laps 3 and 5). It differs
  only on laps 1–2 (official switches to line 1 and back, phantom stays on line 6: 106 bins on lap 2,
  13 on lap 4). So the line is not the steady-state difference.
- **Target speed `OF(0x28)`:** differs on 688/848 same-position bins (laps 2–5). Magnitude on laps 3–4:
  median PH is **+2.0 m/s higher** than OFF; 264/424 bins within 3 m/s, but 54/424 are **+37 m/s**
  (phantom reports 78.9 where the official reports 41.9) — always at section boundaries
  (sections 0, 4, 25, 29, 30). Inside section 26 the phantom's target is 44.0 vs the official's 41.9.

So: the steady-state loss is not a lower target (the phantom's target is *higher*) and not a line
change — it is that the phantom **lifts off the throttle at the section-25/26 corner exit** while the
official stays at full throttle, and cannot use the straight.

## What this does NOT verify

- Whether the 1320 m throttle lift is the phantom's own AI (a slower car ahead in its own conductor)
  or a deliberate lift: the probe traces only phantom slot 0, not the other 11 cars' proximity.
- The captain's route (launcher → GT Mode → race) and pixels — this is the headless `--drive` race.
- Field sizes other than 12, and rated (non-forced) phantom pairs.
