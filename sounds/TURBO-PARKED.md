# Turbo flutter — parked (2026-12-15)

The captain's call: "If we can't nail it we park. And I'll try to make it at home."

## What is done and works

- **Intake pull ("VRIUUUU")** — good, the captain approved it. `src/core/sound_turbo.c`:
  suction band per stage + whistle, rides on GT4's recorded engine bank.
- **PUSH / blow-off** — built (stage 2 small, stage 3 big: 0.3 s sweep 6 k→1.8 k), not yet judged.
- Turbo stage table (spool / boost / formant / whistle) in `sound_turbo.h`.
- Lab mode `--sound-bench <id> <variant> <rpm0> <rpm1> <sec> <out> turbo` renders hold→lift→hold.

## What is NOT solved

The **release / surge "sututut"**. Tried, in order (all via `MOON_TURBO_FLAVOR`, 1..11):

1-5  pitched chirps (tone + noise) → "xylophone / Dry Bones"
6-7  pure noise chops with gaps → still xylophone (a clamp bug made 6-11 render as 5)
8-9  sibilant hiss (ramp 15 ms, hold, hard cut) → "PEERR", ceramic balls
10-11 the guide recipe (Q≈5 bandpass 2.5/3.2 k, 16 Hz, −30 % gain / −4 % rate per pulse,
      falling tone) → **inaudible** (level too low, rms 0.069 vs intake 0.2)

Bug fixed on the way: `if (fl > 5) fl = 5` clamped every flavor to 5. Now clamps to 11.

## References (still the best ground truth)

- **SpartanEngine** `CarEngineSoundSynthesis.cpp` — surge = chop train of the wheel tone + vent noise,
  `surge = (vent*3 + sin(whistle_phase)*0.6) * chop`, rate 24→11 Hz, burst rand 0.7–1.3, whistle −60 % during surge.
- **WattGrowl** (stututu page) — "each stall is a short note… notes fall in pitch… come quicker as the
  pipe empties, 9–13 a second… small turbos hold ~1.5 kHz".
- **rawcommit-dev/engine-sound-synth** — gate 45 %/12 %, 22→9 Hz, BP 2.5 k Q1.3 + HP 500, τ 0.25–0.55.
- **Game Audio Guide** (the captain's file) — BP 1.5–3.5 k **Q 4–8**, 14–18 Hz with `rate *= 0.96` per
  pulse, `gain *= 0.7` per pulse, 2–4 k tone falling per pulse, 2–5 ms comb 30–40 % feedback,
  trigger on **throttle delta** not throttle level, choke if throttle returns.
- **Bodzijun MotorSynth** (Reaper) — surge sine wobble 12–30 Hz on the whistle freq (+220 Hz), BOV ~300 ms.

## Resume plan (highest-value first)

1. **Fix the level first** — flavor 10/11 renders at rms 0.069; find out whether the surge block
   is even firing (log `surge_left` at trigger in the bench trace). "I didn't hear anything" is
   probably a silent path, not a quiet one.
2. Then the **guide's recipe properly**: high-Q bandpass (Q 4–8) with per-pulse ×0.7 gain decay and
   ×0.96 rate — that's the one shape not yet heard.
3. The **hybrid** the captain may prefer: one hand-made 50–70 ms "tu" transient (he makes it at home)
   re-triggered in a train where pitch, volume and cutoff fall per hit + random ±20 % level/rate.
   That is NOT a static loop — every lift differs; the sample is only the single chuff grain.
4. Competing chuffs: compare against a real GTR flutter recording, spectral centroid + chuff shape.
