# Turbo study — what makes each turbo sound like itself (2026-12-14)

For the Sound Lab (sounds/SOUND-LAB.md). Two goals from the captain:
1. a **turbo flutter** layer of our own,
2. **every turbo sounds different** — not one generic whoosh for all kits.

## 1. What actually makes a turbo's sound (the physics, not folklore)

Three separate noises, with different sources and different rules:

| sound | source | pitch rule | when it happens |
|---|---|---|---|
| **whistle / spool** | compressor wheel blade-pass | `f = rpm_turbo × blades / 60` (typical 6+6 blades → 2–12 kHz) | whenever boost is building; rises with boost, **not** with engine rpm |
| **blow-off (BOV)** | compressed air vented to atmosphere | broadband 6 kHz → 2 kHz sweep, 80–150 ms | throttle slams shut with a venting valve |
| **surge / flutter** | air forced **back** through the compressor | 10–30 Hz chuff train, each chuff 8–15 ms of bandpass noise | throttle closes with boost still in it and **no** venting valve (or valve too small) |

Plus the secondary stuff that colours it: internal wastegate flutter (low 25–40 Hz buzz at boost limit),
turbine-housing rumble in the exhaust, and heat-shield rattle. Those are ambience, not the signature.

**The signature is set by four numbers:**
- **spool time** — wheel inertia. Small turbo on a 1.6: 150–250 ms. Big single on a 3.0: 400–800 ms.
- **peak boost** — how bright the whistle gets and how loud the hiss. More boost = higher blade-pass pitch.
- **flutter rate** — surge frequency, 12–25 Hz, higher with more boost and smaller volume. Decays over
  0.3–0.6 s after the lift.
- **valve type** — BOV (one sharp "pshh") vs surge (flutter train). A kit either has a venting valve or it
  doesn't; **a turbo with a strong BOV doesn't flutter** — the air is vented before it can stall the wheel.

## 1b. The intake is the source (captain's model, 2026-12-14)

The turbo layer is **intake-driven**, in two phases with different physics:

- **Hold the throttle → "VRIUUUUUUU"**: the wheel spools and the compressor scoops a ton of air. That's
  the *intake* sucking: a broad suction body (band noise ~400–1500 Hz, centred on the airbox/plenum
  resonance) with the whistle riding on top as boost builds — continuous, rising, stays as long as the
  throttle is held.
- **Let go → "SUTUTUTUTU"**: throttle shuts, the column of air has nowhere to go, it goes back through
  the compressor — the choppy surge train.

So the per-turbo signature is **intake geometry**, not just wheel size:
- plenum/airbox volume + pipe length → Helmholtz formant `f = (c/2π)·√(A/(V·L))` → the "vowel" of the
  VRIUUU (what it sounds like *sucking through*).
- filter type (stock box vs cone) → how much hiss/howl leaks out.
- pipe diameter → turbulence whistle (tighter pipe = brighter).
- kit tier → spool time + peak boost (how fast VRIUUU rises, how loud SUTUTUTU is).

The surge (SUTUTUTU) is the same wheel, same pipe — so the vowel of the pull and the vowel of the stutter
must match: same formant filter, just chopped into 8–15 ms chuffs.

## 2. What GT4 actually gives us (measured)

- TURBINEKIT is SpecDB table **0xE**, the setup holds it at **setup+0xB0**; `race_audio.c` reads
  `row[9]` as the kit stage and maps 0..3 → folders `turbo0..3` (variant = stage + 4, 4..7).
  That's the whole variety GT4 ships per car: **four recorded turbo loops, one per kit tier**.
- So "every turbo sounds different" cannot come from the disc — GT4 itself only has the 4 tiers.
  The per-turbo variety has to be **synthesized on top of the loop**, keyed to the kit row.
- Supercharger is separate (`type 28`, stage 1) — same idea, different physics (see §5).

## 3. Per-turbo signature — derived from data we already have

Deterministic from the kit row + engine, no hand tuning per car:

| parameter | from | range |
|---|---|---|
| `spool_ms` | kit tier (higher tier = bigger wheel = slower) | 220 / 300 / 380 / 460 ms |
| `peak_boost` | kit tier | 0.55 / 0.75 / 0.95 / 1.2 |
| `whistle_hz` | `(bladepass base) × (0.9 + 0.2 × kit_rand)` , base from cylinders | 2.2 k – 9 k Hz |
| `flutter_hz` | `12 + 18 × boost` | 12–34 Hz |
| `valve` | kit tier: t0/t1 = surge (no BOV), t2 = small BOV, t3 = big BOV (flutter reduced) | — |
| `flut_amp` | `−16 dB` under engine; `−10 dB` if `valve == surge` | — |

`kit_rand` = a stable hash of the TURBINEKIT row id (`hash % 1000 / 1000`), so **every kit row on every
car gets its own centre frequency** — same tier on two cars is not the same sound.

## 3b. The 3 turbo stages (what changes per level)

Measured in `race_audio.c:485-488`: the TURBINEKIT row's level byte (`row[9]`) is only used as
"turbo present" (`variant += 4`), so **stages 1/2/3 currently play the same loop**. The stage is what
the synthesized breathing should key off. Bigger turbo = slower, deeper breath:

| stage | spool (inhale) | boost | formant (vowel) | whistle | SUTUTUTU |
|---|---|---|---|---|---|
| **1 — small** | 180 ms, rises fast | 0.55 | high (small plenum) | quiet, high (7–9 k) | fast and light, ~30 Hz, 0.3 s tail |
| **2 — mid** | 320 ms | 0.85 | mid | present (5–6.5 k) | ~20 Hz, 0.45 s |
| **3 — big** | 500 ms, long pull | 1.25 | deep (big plenum) | loud, lower (2.5–4 k) | slow heavy chuffs ~12 Hz, 0.6 s; biggest BOV |

Same shape as a breath: stage 1 is a quick shallow one, stage 3 is a big deep inhale and a heavy exhale.

**Design rule (captain, 2026-12-14):** flutter must **not** be a stage-1 exclusive. Weak turbos flutter most
in real life, but if only stage 1 sutututs, people pick stage 1 on purpose just for the sound (a known
player behaviour). So every kit without a blow-off valve flutters — stage 1 fast/light, stage 2 mid,
stage 3 slow/heavy — the stage changes the *character*, never the presence. PUSHH belongs to the valve,
which is a kit trait, not a stage.

## 4. The flutter layer (the thing the captain asked for)

**Layer A — the VRIUUUUUUU (pull, throttle held):** continuous intake suction. Band noise 400–1500 Hz
through the car's intake formant (params from §1b), amplitude `∝ throttle × flow(rpm)`, rising with
boost as the wheel spools (`spool_ms` tells you how fast); a narrow whistle (blade-pass, 2–9 kHz) rides
on top at `−8 dB` under the suction body. Fades out as boost caps. This is the "scooping a ton of air"
part and it must be there before the throttle is ever lifted.

**Layer B — the SUTUTUTUTU (lift):** the surge train. Trigger: **throttle drops below 5 % while
`boost > 0.5` and `rpm > 3000`** (the lift edge already exists in `gt4_car_backfire_step`).
Same formant filter as Layer A, chopped:

```
while (flutter_left > 0)
    rate   = 12 + 18 * boost                     // chuffs per second
    each chuff: 8-15 ms of white noise through a 2.5-7 kHz bandpass (Q ~ 3)
                × exp(-t/0.06) decay, ±20 % random level
    envelope: exp(-t / (0.25 + 0.35 * boost))   // 0.3-0.6 s tail
    gain: -16 dB (surge), -10 dB scaled by flut_amp
    gate: TURBINE row present AND valve != BOV (tier 2/3 only get a short residual)
```

Cost: ~40 lines, all in `race_audio.c` next to the engine mixer. No new assets.

## 5. Blow-off — the "PUSHH" (for the kits that have the valve)

Some turbos don't flutter at all: they vent. On lift the valve dumps the boost to atmosphere — one
sharp broadband "PUSHH", not a stutter train. That's a different air path from surge (§1b): surge is
air going back through the compressor (the chuff train), blow-off is air going out sideways through a
valve. So on a PUSHH kit the SUTUTUTU is **absent** and the VRIUUUU pull simply ends with the burst.

One burst on the same lift edge: white noise → bandpass sweeping 6 kHz → 2 kHz over 90–130 ms,
exponential decay, peak −12 dB. Tier 2 (small valve): a modest PUSHH plus a short residual flutter. Tier 3 (big valve): PUSHH only, no
SUTUTUTU at all. Tier 1: no valve — full flutter.
This is the "pshh" that replaces the flutter on those kits.

## 6. Supercharger (same structure, no lag)

Mechanical, so: **no spool time, no flutter, no blow-off**. Whine locked to engine rpm
(`f = rpm × pulley_ratio × lobes`), present from idle, tighter Q (≈ 8), plus a faint gear whine.
Audible at idle is the giveaway. Same `valve = none` gating.

## 7. Where it plugs in

- `race_audio.c` per-car init already reads the TURBINE row (`fetch_row(garage, 0xb0, row)` → `row[9]`);
  extend that read to keep the kit tier + a hash of the row id → `turbo_voice` struct per car.
- Boost value: the engine control already computes a load/boost proxy for the layers; reuse it (defined
  once, shared by whistle and flutter).
- Sound Lab: `--sound-bench` needs a `boost` input so the flutter can be tested offline before a race —
  add a `--boost` sweep or derive `boost` from throttle × rpm during a gear pull.
- `MOON_SOUND_VARIANT` stays the A/B hook (0..3 stock exhaust, 4..7 turbo tiers).

## 8. Open questions for the captain

- Flutter on tier 3 (big BOV) — full flutter, or BOV only? (I lean BOV only: that's what the part is.)
- Should the whistle be audible above the engine at idle-throttle blips, or only under load?
