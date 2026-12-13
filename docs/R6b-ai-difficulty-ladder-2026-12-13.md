# R6b — retune the AI difficulty ladder until the order is real (measured 2026-12-13)

R6 wired `race.ai_difficulty` through to the race but left the old multiplier table, and that table was
not a ladder: fastest→slowest it read **hard 91.79 < vanilla 92.06 < medium 94.39 < ruthless 96.68 < easy
97.50**. Ruthless, the hardest mode, was 5 s/lap slower than hard because its brake trim ×1.35 and steer
rate ×1.22 made it over-brake and over-commit. R6b retunes the five input fields only — throttle ceiling,
brake trim, steer rate, steer gain, corner speed — so the measured order matches the captain's intent.

## What changed (`src/core/physics/race_run.c`, `ai_diff_mul`)

| field (offset) | easy | medium | hard | ruthless |
|---|---|---|---|---|
| throttle ceiling (0x6c) | 0.80 → **0.84** | 0.92 → **0.93** | 1.00 → **1.07** | 1.02 → **1.14** |
| brake trim (0x00) | 0.90 | 1.02 | 1.12 | 1.35 → **1.12** |
| steer rate (0x60) | 0.65 | 0.88 | 1.15 | 1.22 → **1.15** |
| steer gain (0x0c) | 0.85 | 0.95 | 1.10 | 1.14 → **1.10** |
| corner speed (0x04) | 0.96 | 1.00 | 1.03 | 1.15 → **1.03** |

Throttle ceiling is the pace lever: a sweep around hard showed ~0.5 s/lap gained per +0.04 throttle,
saturating near ×1.14. Raising corner speed or lowering brake made the car **slower** (over-commit and
under-slow), so HARD and RUTHLESS now share one clean chassis and differ only in throttle; RUTHLESS keeps
its broader awareness/overtake/defence row set (the craft layer is keyed on mode, not on these numbers).
EASY and MEDIUM keep their low steer rates (the "visible mistakes" / "mistakes rare" character) and only
their throttle moved. No mass, engine or tyre was touched; nothing outside these five profile inputs is
written, so vanilla still writes zero bytes.

## Harness (identical to R6)

6 officials + 1 phantom, `race.phantoms=1`, `race.field_size=7`, Tsukuba, `s500_63`, rolling start,
`MOON_RACE_LAPS=5`, `MOON_RACE_SPEED=12`, `MOON_PHANTOM_POS_TRACE=1`, real X11 window (Xvfb :95,
llvmpipe), normal race (`--drive`, player car left idle so official medians come from the AI cars 1..5).
Lap times are the deterministic `total`-crossing of each `len`, laps 2+, median of all official samples;
phantom median the same way. 3 runs per mode.

## Result — every mode in band, monotonic

| mode | official lap median, runs 1/2/3 (s) | Δ vs vanilla 92.06 | band | verdict | phantom median (s) |
|---|---|---|---|---|---|
| vanilla | 92.09 / 92.06 / 92.06 | 0 | 0 (unchanged) | pass | 100.70 |
| easy | 96.02 / 96.02 / 96.02 | **+3.96** | +2.5 .. +5.0 | pass | 104.98 |
| medium | 93.34 / 93.34 / 93.34 | **+1.28** | +0.8 .. +2.0 | pass | 103.56 |
| hard | 90.55 / 90.55 / 90.55 | **−1.51** | −0.8 .. −2.5 | pass | 98.71 |
| ruthless | 88.94 / 88.94 / 88.94 | **−3.12** | −2.5 or better | pass | 97.59 |

Official order fastest→slowest is ruthless 88.94 < hard 90.55 < vanilla 92.06 < medium 93.34 < easy 96.02 —
a real ladder. The phantom field moves in the **same order** (ruthless 97.59 < hard 98.71 < vanilla 100.70 <
medium 103.56 < easy 104.98): a phantom beside an official is on the same mode scale. The ~8–10 s
phantom-vs-official gap is the pre-existing conductor deficit from R5, not the mode, and it does not
change the ranking.

## Vanilla is untouched — R6's frame-stream hash, bit for bit

Vanilla writes nothing (`ai_diff_apply` returns at the top for mode 0), so the six officials' `pos table`
physics-frame stream is byte-identical to R6's. Reproduced on the exact R6 harness
(field 12, `MOON_RACE_LAPS=2` = three timed laps, `MOON_RACE_SPEED=12`):

| window | R6 hash | R6b hash |
|---|---|---|
| officials id 0..5, f ≤ 12000 | `f177f3af84ebcdb4…` | `f177f3af84ebcdb4c301e3870ba1832f4d6fb619af77de8ad27d9f911b4aedd6` |
| officials id 0..5, f ≤ 33000 | `586e19542eefd7bb…` | `586e19542eefd7bba1a35f8eb1fbda20c7e1ae14dfb17ddd8ba79ecf50bda274` |

The full official stream is also identical to R6's `vbase.log` line-for-line up to the common frame.

## The row in the game, with a picture

Real X11 window (`Xvfb :95`, 1280x720, llvmpipe GL), the studio room opened with
`--studio ford_gt_no_stripe_05`, the OPTIONS panel driven to its **TWEAKS** tab
(`MOONSTUDIO_OPTIONS=6`) at the **AI Difficulty** row (`MOONSTUDIO_OPTIONS_ROW=16`), engine `--shot`.
The row is visible and reads **< Vanilla >**:

- full page: `docs/R6b-tweaks-ai-difficulty-2026-12-13.png`
- the row crop: `docs/R6b-tweaks-ai-difficulty-row-2026-12-13.png` (470×34, crop +24+485)

![OPTIONS -> TWEAKS, AI Difficulty = Vanilla](R6b-tweaks-ai-difficulty-2026-12-13.png)

![AI Difficulty row](R6b-tweaks-ai-difficulty-row-2026-12-13.png)

The parity gate agrees: `parity: open row=16 AI Difficulty default=Vanilla current=Vanilla`
and `closed row=7 …`.

## What was not verified

- Official–official contacts are not instrumented, so "no mistakes" for hard/ruthless is a lap-median
  result (fast and clean on the median), not a counted zero-contact claim.
- The medians are from the 6+1 field that isolates the mode; the captain's 12-car default is
  traffic-dominated and not measured here.
- Xvfb (llvmpipe) is a real X11 window and the engine's real font/disc art, but it is a software
  renderer, not Baki's GPU.
