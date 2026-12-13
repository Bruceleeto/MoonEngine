# R6c — one run, both metrics, per-lap splits (measured 2026-12-13)

R5c said a lone `s500_63` phantom matches the official; R6/R6b said it is ~9 % slower. Both cannot
be true. This is one 10-lap run of the R5c "run A" field, with **both** metrics and every lap split
printed, so the contradiction is settled by numbers rather than by re-running two different windows.

## The run

Same field as run A: 6 officials + 1 phantom, `s500_63`, tsukuba (rolling), `MOON_RACE_LAPS=10`,
`MOON_PHANTOM_CAR=s500_63`, `MOON_PHANTOM_CMP_TRACE=1`, real window (1280x720) on `DISPLAY=:95`.

```bash
MOON_RACE_LAPS=10 MOON_RACE_SPEED=8 SDL_AUDIODRIVER=dummy MOON_PHANTOM_CAR=s500_63 \
  MOON_PHANTOM_CMP_TRACE=1 DISPLAY=:95 XDG_DATA_HOME=/tmp/r6c.xdg \
  ./build-linux/MoonEngine /mnt/ssd/gt4/gt4.iso --drive --race-course tsukuba \
  --race-car s500_63 --field-size 7 --window 1280x720
```

**This run is the same field as R5c's run A.** The start matches byte for byte:
`phantom start: i=0 slot=6 kind=2 dist=-520`, `cmp id: OFF src=5 ... red=10000 ... | PH kind=0
red=10000 ...` (identical r1..r4), and the first 40 000 `cmp:` lines hash to
`d878012f71a9c42b0297970dc22789d8` — the exact md5 R5c reported for A≡C. So any difference below is
the window/statistic, not a different race.

Lap crossing = frame at which the `cmp:` lap counter increments, time = frame / 60 (fixed 1/60 physics
step; `MOON_RACE_SPEED=8` only scales wall clock, proven in R5c by the A≡C md5).

## Every lap split (seconds), official source slot 5 vs phantom

| lap | official | phantom |
|---|---|---|
| 1 (rolling stub) | 15.783 | 19.917 |
| 2 | 92.917 | 95.833 |
| 3 | 90.867 | 93.667 |
| 4 | 89.883 | 87.083 |
| 5 | 89.717 | 92.117 |
| 6 | 91.083 | 88.633 |
| 7 | 89.583 | 93.633 |
| 8 | 89.417 | 90.250 |
| 9 | 94.217 | 87.167 |
| 10 (finish) | 89.650 | **126.883** ← post-race crawl |

## Mean / median of laps 2+

| car | window | n | mean | median |
|---|---|---|---|---|
| official | laps 2–10 (literal "laps 2+") | 9 | 90.815 | 89.883 |
| phantom  | laps 2–10 (literal "laps 2+") | 9 | 95.030 | 92.117 |
| official | laps 2–9 (actual racing laps) | 8 | **90.960** | **90.375** |
| phantom  | laps 2–9 (actual racing laps) | 8 | **91.048** | **91.183** |
| official | laps 3–6 (R5c's window) | 4 | 90.388 | 90.375 |
| phantom  | laps 3–6 (R5c's window) | 4 | 90.375 | 90.375 |

The R5c numbers reproduce exactly: its "laps 2–5" are this run's crossing laps **3–6** (the rolling
stub is its lap 1), giving official **90.39** and phantom **90.38** — the same 0.01 % gap.

## Laps completed

Both cars' lap counters reach 10, but not on the same lap:

- **Official** finishes its 10th lap (`MOON_RACE_LAPS=10`) at frame 49 987 (t = 833.1 s) and keeps
  lapping normally after the flag (lap 11 = 89.8 s).
- **Phantom** crosses its 10th lap at frame 52 511 (t = 875.2 s) — **42.1 s after the official**.
  At the moment the official took the flag the phantom had run 9 full laps and was ~0.87 through its
  10th, i.e. it does **not** finish on the lead lap; it crawls over the line.

## Was the phantom ever held?

**No — 0 frames.** With the official's throttle binned by 1 m course position, there are **0** phantom
frames with throttle < 0.05 while the official is flat there (> 0.95). There is no throttle-off hold.

There *is* a different event: from frame **49 854** (t = 830.9 s, i.e. the race-end moment — the
official crosses its finish lap 2.2 s later) the phantom's speed is pinned at **8.4–8.6 m/s** with
`thr=1.00 brk=0.00 tgt=35.9`, and it never recovers (175 281 such frames to the end of the log). This
is a full-throttle physical crawl at the race end, not the AI lifting and not a throttle hold. It is
what makes the phantom's lap 10 read 126.9 s.

## The one-line answer

**Yes — in an identical car with no other phantom on track the phantom matches the official** (racing
laps 2–9: mean **91.05 vs 90.96 s**, +0.10 %; median **91.18 vs 90.38 s**, +0.89 %). **R6/R6b's
phantom median of 100.70 s was measured wrongly:** it folded the final lap's post-race crawl (here
126.9 s at 8.5 m/s under full throttle, after the official crossed the 10-lap finish) into the median
of a 5-lap race whose finish landed inside its last lap. That is a race-end artifact, not a pace
deficit, so R5c's 90.38 / 90.39 conclusion stands unchanged.

## What this does NOT verify

- The captain's route (launcher → GT Mode → screen) and pixels — this is the headless `--drive` race.
- The exact mechanism of the phantom's race-end crawl (separate conductor torn down when the race ends
  vs a rival-bridge block); only the timing and the throttle/brake/target state are measured here.
- Why R6's 5-lap median lands at exactly 100.70 (that run is not re-executed here; only the mechanism
  that inflates a finish lap — reproduced here as 126.9 s — is shown).
- Whether a *rated* (non-forced) lone phantom behaves the same; only the forced same-car pair is used.

## Artifacts

- Build: `/home/or/moonengine/build-linux/MoonEngine` (target `MoonEngine`, `ninja: no work to do`).
- Raw log: `/mnt/ssd/moon-work/r6c-20261213T123135Z/run.log` (284 561 `cmp:` lines),
  `run.out`. `/tmp/r6c.xdg` = throwaway XDG with the copied real `options.ini`.
