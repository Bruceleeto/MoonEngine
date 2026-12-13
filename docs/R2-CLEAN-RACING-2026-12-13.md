# R2 — Clean racing, measured (2026-12-13)

Recipe R2 of `docs/DISH-2026-12-13.md`. Code: `src/core/physics/ai_race_craft.c`
(B2 continuous lateral offset, B3 pass-before-braking, C1 one block per corner).
The R2 layer is gated by `MOON_AI_CLEAN`; the craft layer itself stays behind
`--ai-lab` or `MOON_AI_DRIVE_NORMAL`. Control = same race, `MOON_AI_CLEAN` unset.

## Method

Foreground, one Xvfb per run, 800x600 Vulkan, `--ai-lab --ai-lab-all hard --drive`,
`--race-course tsukuba`, `MOON_RACE_LAPS=5`, phantoms off (0), telemetry
`MOON_AI_LAB_TRACE=1` + `MOON_CRAFT_LOG`. Each run capped at 620 s; both members of a
pair ran concurrently under the same load. Timed laps = `ai lap:` with `lap>=2`
(lap 1 is the start-line crossing). Run dir: `/tmp/r2final-1797149746`.

- Mixed fast/slow: hero `r34_skyline_gtr_m_nur_02` vs 5× `acura_nsx_91`, 6 officials.
- One-make: 6× `r34_skyline_gtr_m_nur_02`.

## Numbers

| field | run | timed laps | lap median | min | max | contacts | contact_frames |
|---|---|---|---|---|---|---|---|
| mixed | control | 45 | 70.68 s | 66.03 | 96.00 | 0 | 0 |
| mixed | R2 on | 44 | 70.84 s | 65.63 | 95.63 | 0 | 0 |
| one-make | control | 49 | 65.68 s | 63.81 | 95.44 | 0 | 0 |
| one-make | R2 on | 49 | 65.13 s | 60.08 | 95.53 | 0 | 0 |

Field pace vs control: mixed **+0.16 s** (noise ~0.2 s), one-make **-0.55 s** (faster). No field got slower.

Second moves: `BLOCK_REFUSED=0`, executed second moves = 0 in all four runs.

Track cut: none. Shortest timed lap / median = 60.08/65.13 = **0.92**; no lap under 0.5× median, no skipped distance.

R2 activity (proves the gate fired, not inert):
- mixed on: `LATERAL=21`, `PASS_NO(braking)=119`, `COMMIT=21`, `PASS_DONE=6`, `ABORT(braking)=49`
- one-make on: `LATERAL=13`, `PASS_NO(braking)=85`, `COMMIT=13`, `PASS_DONE=1`, `ABORT(braking)=59`
- control runs logged none of `LATERAL`/`PASS_NO`/`BLOCK_REFUSED`.

Car 0 (lab hero slot) stayed ~95 s median in every run (on and off alike), unchanged by R2.

## Gates

- 0 avoidable contacts — **hold** (craft `CONTACT`=0, HUD contact/contact_frames=0).
- 0 second moves per corner — **hold** (observed = 0).
- No track cut — **hold**.
- Field not slower than control beyond noise — **hold**.

## What this does not verify

- **C1's block/refuse path did not fire this run:** `DEFEND_ON=0` everywhere (no car
  closed to the defend threshold), so "0 second moves" is the observed count, not a
  test of the BLOCK_REFUSED branch. The refusal logic is unexercised here.
- Normal non-lab race with env unset was not re-run this turn; the craft gate that
  keeps it inert is unchanged from R1. Linux build green; Windows build not run this turn.
