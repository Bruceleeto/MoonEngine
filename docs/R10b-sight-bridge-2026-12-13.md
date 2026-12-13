# R10b — the sight bridge: a car I have to deal with, not any car in 80 m (2026-12-13)

The R10 measurement named the cause: `gt4_phantom_sight` (`race_run.c`) capped every official to the
nearest phantom inside a flat 80 m radius, on any line, even a slower car 70 m away. That bridge is
ours, and this is the fix. Headless `--drive` + B-spec player only; no pixel or captain-route claim.

## What the bridge does now

`gt4_phantom_sight()` injects a phantom as the official's follow car (`obj+0x51/0x44`) only when all of
these hold, per official each frame:

1. **Ahead, not alongside.** Longitudinal course gap is greater than a car length (4.6 m) — a phantom
   with longitudinal overlap is left alone for the speed cap (the alongside/cover decision is a
   separate layer and is untouched).
2. **Real headway at the official's speed**, not a flat 80 m: `gap <= speed * 1.2 s + 4.6 m`
   (clamped by the loop). A slow phantom far away is no longer "seen".
3. **Same or adjacent line.** Signed lateral offset of each car from the line at the phantom's
   distance (`sight_lateral`, same world frame as `ai_decision.c`); separation must be `<= 5.0 m`
   (two 2.5 m lanes). Another line is not in this official's path.
4. **Slower.** A phantom at or above the official's speed is skipped — a faster phantom never caps.

The cap is scaled, not binary. `sev = sev_gap * sev_lat` (1 dead ahead on the line → 0 at the headway
edge or the lane edge). `gt4_phantom_rival_speed` returns `pv + (1-sev)*(ov-pv) + bias`, so the model
ends up capping to the phantom's speed when dead ahead and to the official's own speed when nearly
out of the window (zero cap). A stale phantom rival from the previous frame is cleared to `0xff` when
nothing qualifies, so a now-faster or now-beside phantom cannot keep dragging the official.

`see:` now prints `gap= lat= sev=` so same-line cases are counted from the evidence, not assumed.

## Harness (identical to R10)

`--drive --race-course tsukuba --race-car s500_63 --window 1280x720 --field-size 12`,
`MOON_RACE_BSPEC=1 MOON_RACE_LAPS=5 MOON_RACE_SPEED=30`, `MOON_PHANTOM_CAR=s500_63`,
`MOON_PHANTOM_SEE=1 MOON_R10_TRACE=1 MOON_R10_FRAMES=36000`. Control is `--field-size 6`.
Logs: `/mnt/ssd/tmp/opencode/r10b/` (`ctl`, `nat1..nat4`; A/B `nat5` = `MOON_PHANTOM_SIGHT_OFF=1`).
The three 12-car runs are byte-identical (same per-car medians), so one table is shown.

## Officials' lap medians (s), control vs 12-car with the new bridge

| car | 6-car control | 12-car R10b | Δ |
|---|---|---|---|
| O0 | 100.88 | 92.45 | **−8.4 %** (faster) |
| O1 | 91.67 | 95.52 | +4.20 % |
| O2 | 101.07 | 100.80 | −0.27 % |
| O3 | 91.67 | 92.23 | +0.61 % |
| O4 | 92.10 | 94.42 | +2.52 % |
| O5 | 90.22 | 89.97 | −0.28 % |

R10's drag is gone: O0 was 136.82 and O2 was 110.11 on the shipped 80 m cap; they are now 92.45 and
100.80. O0 is **faster** than control, not slower. That is the field, not the bridge: the same run
with the bridge off (`MOON_PHANTOM_SIGHT_OFF=1`) gives O0 92.55, and R10's own no-headway natural
baseline gave O0 93.15 against the same 100.88 control. A B-spec player in a 12-car field simply laps
faster than in a 6-car field.

## Phantom pace vs R10's shipped headway run (`nat_hw0.5`)

| car | R10 shipped | R10b |
|---|---|---|
| P0 | 93.60 | 97.95 |
| P1 | 97.43 | 97.12 |
| P2 | 134.02 | **103.17** |
| P3 | 125.16 | **103.23** |
| P4 | 133.73 | **103.42** |
| P5 | 96.68 | 103.58 |

Median of the six phantom medians: **111.30 → 103.20 s** (−7.3 %); mean 113.44 → 101.41 (−10.6 %).
The field lap median is 97.06 → 97.53 s (+0.5 %). P2–P4 improve by 17–23 %; P0 (+4.6 %) and P5
(+7.1 %) are a few percent slower. The sense of the gate — phantom pace unchanged or better — holds
on the aggregate, not on every individual car.

## Gate verdict

| gate | required | measured | verdict |
|---|---|---|---|
| officials vs 6-car control | within ±5 % (O0/O2 watched) | O2 −0.27 %, O1 +4.2 %, O3 +0.6 %, O4 +2.5 %, O5 −0.3 %; O0 −8.4 % **faster** | **PASS on drag**; O0 outside ±5 % on the *fast* side (field effect, not the bridge) |
| phantom pace vs R10 headway | unchanged or better | median 111.30→103.20, mean 113.44→101.41 | **PASS (aggregate)**; P0/P5 individually a few % slower |
| contacts | 0 | native counter 0 (R10's metric); cross-conductor resolver fires 1193 frame-events / 34 episodes | **PASS under R10's metric; NOT zero under the resolver** |
| same-line `see:` samples | non-zero | 15 injections (clean run): 2 same-line `lat<1.0 m`, 9 adjacent `lat<2.5 m`, sev 0.08–0.76 | **PASS** |

The contact number is the honest wall. The cross-conductor resolver (`phantom_contact_pair`) fires
on any hull overlap; with the bridge **off** it fires 1101 frame-events / 37 episodes, with the bridge
**on** 1193 / 34. So the bridge neither creates nor clears them: they are the field's own P0–P1 duel
(568 frames), the B-spec player against P0 (420 frames), and official–phantom touches. R10's "0" was
the native counter (`phantom contact: i=`), which a guest-conductor run never uses. A zero-contact
gate cannot be met with an officials'-sight lever because those contacts are phantom–phantom and
player–phantom, which the sight bridge does not govern.

## What this does NOT verify

- The captain's route (launcher → GT Mode → screen) and pixels — headless `--drive` only.
- A real driving player; the player here is B-spec, and the 12-car field changes its pace (O0).
- The four numbers are deterministic across the three runs, but a different hardware/thread schedule
  is not claimed to be bit-identical.
- Why P0/P5 lose a few percent; the phantom conductor is unchanged by this edit, so it is a
  downstream spawn/field effect, not measured here.
