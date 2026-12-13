# R5c — traffic or the phantom's own step (measured 2026-12-13)

Question from `docs/DISH-2026-12-13d.md`: the gate measured a phantom in the identical car ~8–10 %
off the official's pace (`docs/R5-GATE-phantom-pace-2026-12-13.md`) and R5b put over half the gap
on the main straight, where the phantom lifts while the official stays flat. Is the deficit **traffic
inside the phantom conductor**, or the **phantom AI step itself**?

Same car everywhere: the phantom is forced to `s500_63`, official slot 5 is `s500_63`
(`--race-car s500_63`; the fixed `--drive` opponents end in `s500_63`). `MOON_PHANTOM_CMP_TRACE`
traces source official = slot 5 and phantom = slot 0 side by side; the `cmp id:` line confirms both
are the same model (red=10000, r1..r4 identical).

## The three runs

| run | course | field | phantom placement (`phantom start:`) |
|---|---|---|---|
| **A** | tsukuba (rolling) | `--field-size 7` → 6 officials + 1 phantom | slot 6, `dist=-520` (120 m behind official 0) |
| **B** | tsukuba (rolling) | `--field-size 12` → 6 officials + 6 phantoms | slot 6, `dist=-420` (20 m behind official 0) |
| **C** | tsukuba (rolling) | `--field-size 7` → 6 officials + 1 phantom | slot 6, `dist=-520` (same as A) |

Commands (throwaway XDG holding the real `options.ini`; run on `DISPLAY=:95`):

```bash
T=$(cat /tmp/r5c.xdg)
MOON_RACE_LAPS=10 MOON_RACE_SPEED=8 SDL_AUDIODRIVER=dummy MOON_PHANTOM_CAR=s500_63 \
  MOON_PHANTOM_CMP_TRACE=1 DISPLAY=:95 XDG_DATA_HOME="$T" \
  ./build-linux/MoonEngine /mnt/ssd/gt4/gt4.iso --drive --race-course tsukuba \
  --race-car s500_63 --field-size {7|12} --window 1280x720
```

Deviation from the recipe stated up front: the recipe says `MOON_RACE_LAPS=5`, but with 12 cars the
5-lap race's finish falls **inside lap 5** and the official (slot 5) collapses under traffic
(130 s lap), wrecking the same-car baseline. So all three runs use `MOON_RACE_LAPS=10` and laps 2–5
are read mid-race. `MOON_RACE_SPEED` only multiplies wall-clock dt; physics is the fixed 1/60 step —
proven below (A at speed 8 and C at speed 5 produce byte-identical `cmp:` streams).

## Why A and C are the same field

A lone phantom is placed by `race_start_at` (`src/core/physics/session.c:1069`):
`back = START_DISTANCE + (CAR_COUNT - slot - 1) * gap`. With one phantom `CAR_COUNT = p = 1`,
slot 6, gap 20: `-400 + (1 - 6 - 1)*20 = -520`. The recipe's "1 phantom that starts last" and the
lone-phantom default are therefore the *same placement*: the whole six-official field is already in
front of it. C was run with `MOON_RACE_SPEED=5` vs A's 8; the first 40 000 `cmp:` lines have the same
md5 (`d878012f71a9c42b0297970dc22789d8`), and the lap table below is identical. **A ≡ C.** There is
no knob that puts a single phantom at the back *and* somewhere other than this — the p=1 formula
already does it.

## Per-car result (same car: official slot 5 vs phantom 0)

Laps 2–5, `mean speed` = mean of the per-frame `spd` field over laps 2–5; `lift` = phantom frames
with throttle < 0.05 while the source official's throttle at the same 1 m course position is > 0.95.

| run | official mean lap | phantom mean lap | Δlap | official mean spd | phantom mean spd | Δspd | lift / frames |
|---|---|---|---|---|---|---|---|
| **A** | 90.39 s | 90.38 s | **−0.01 %** | 23.090 m/s | 23.142 m/s | **+0.23 %** | 51 / 21690 (0.2 %) |
| **C** | 90.39 s | 90.38 s | −0.01 % | 23.090 m/s | 23.142 m/s | +0.23 % | 51 / 21690 (0.2 %) |
| **B** | 101.02 s* | 98.88 s* | −2.13 %* | 20.647* | 21.129* | +2.34 %* | 638 / 23730 (2.7 %) |

\* B's laps-2–5 window is **contaminated**: from lap 5 the *official* itself is stuck in the phantom
traffic and crawls (~10 m/s, 130 s lap), so it is no longer a clean reference. Measured on the clean
**laps 2–4**, B reproduces the gate:

| run (laps 2–4) | official | phantom | Δlap | Δspd | lift / frames |
|---|---|---|---|---|---|
| **B** | 91.13 s | 102.34 s | **+11.21 s (+12.3 %)** | **−10.97 %** | **1209 / 18422 (6.6 %)** |
| **A** | 90.16 s | 90.96 s | +0.80 s (+0.89 %) | −0.69 % | 34 / 16372 (0.2 %) |

The phantom's per-lap split in A is noisy (93.7 / 87.1 / 92.1 / 88.6 s) but the four-lap total and
the frame-mean speed both land on the official; the window total is the number to trust, not the
individual laps.

## Decision

**A matches the official within noise (<1 %).** Mean lap is identical (−0.01 %) and mean speed is
+0.23 % over 21 690 phantom frames; the phantom lifts where the official is floored on 0.2 % of
frames versus 6.6 % in the 6-phantom field. C, byte-identical to A, confirms the point: putting the
whole official field in front of a lone phantom does **not** slow it — the two run in separate
conductors (`PHANTOM_COND` vs `COND`), and the only cross-conductor coupling is the 5 m rival bridge
(`phantom_bridge_update`, `src/core/physics/race_run.c:3161`).

So by the recipe's own rule: **the ~9 % deficit is traffic inside the phantom conductor, not the
phantom AI.** With six phantoms in one conductor they slow each other (B: −11 % pace, 6.6 % phantom
lifts off the official's throttle), and the officials get dragged in too. This is a field-composition
question, not a code fix. No behaviour was changed.

## What this does NOT verify

- The captain's route (launcher → GT Mode → screen) and pixels — this is the headless `--drive` race.
- Why B's officials collapse after lap 5 (sight-injection follow vs a physical block); not separated
  here, and not needed for the decision.
- Whether a *rated* (non-forced) phantom pair behaves the same; only the forced same-car pair is measured.
- The per-lap phantom split's alternation (±2.8 s) — window totals are trusted, the per-lap counter is not.

Raw logs: `/mnt/ssd/moon-work/r5c-20261213T123821Z/` (`A2.log`, `B2.log`, `C.log`, and the 5-lap
`A.log`/`B.log`).
