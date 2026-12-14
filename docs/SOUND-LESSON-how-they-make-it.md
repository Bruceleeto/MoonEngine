# Lesson: how engine sound is actually made (craft level)

Follow-up to `SOUND-STUDY-2026-12-14.md`. That one was the map; this is the workshop.

## 1. The recording session

**Where:** a chassis dyno (car on rollers, load applied) or a track/runway straight.

- Dyno wins for loops: the operator holds an exact rpm for as long as you want, no wind,
  no tyre noise, and you can walk around placing mics. Nick Wiswell (Turn 10): "A car and a
  chassis dyno… an 8–10 channel recorder… an hour or two."
  (https://designingsound.org/2012/02/26/interview-with-nick-wiswell-audio-director-of-turn-10)
- Track wins for load character: the car is actually pulling, which is the sound players
  want. Forza Horizon records acceleration runs in 2nd/3rd gear on a runway.

**Mic plan (typical, 8–10 channels):**
- 2–3 in the engine bay (mechanical, low end, injector/valvetrain tick)
- 1 on the intake / airbox (the "gulp" — the WOT induction roar)
- 2–3 per exhaust pipe, at different distances (close = rasp, far = body)
- 1 on the turbo/supercharger if fitted
- interior pair (front and back) for the cockpit camera
- ambisonic mic in the cabin for surround
  (https://reddit.com/r/LocationSound/comments/14gffk8/wonder_if_you_can_share_your_techniques_on_car)

**What they ask the driver/dyno to do** (this list *is* the sound design):
1. idle, 10 s
2. steady holds every 500 rpm (250 rpm below 2500)
3. full-throttle acceleration ramp through the whole range
4. deceleration ramp, off-throttle, redline to idle
5. upshifts and downshifts, with the throttle lift
6. overrun: off-throttle at high rpm (pops, burbles)
7. throttle blips and snaps
8. turbo: spool-up, wastegate chatter, blow-off

## 2. The edit

- **Find the loop point.** You need a window where the waveform repeats at the firing
  frequency. Editors cut on firing-cycle boundaries (or zero crossings) so the loop has no
  click; 1–2 s is typical.
- **Measure the real rpm, don't trust the tacho.** Boom Library's formula:
  `loop_f0 × 60 ÷ cylinders × 2 = actual rpm`. Dyno tachs drift; if you label a 4013 rpm
  loop as "4000", every crossfade will beat.
  (https://www.boomlibrary.com/blog/the-car-engine-sound-primer-mike-caviezel/)
- **Same pitch curve for every loop.** All loops of a car go on one pitch-vs-rpm curve so
  neighbours are in tune where they overlap; crossfades are ~250 rpm (125 for the 250 rpm
  loops).
- **Trim the load.** On-throttle loops, off-throttle loops, and sometimes a "mid" set;
  the engine's timbre changes more between on and off throttle than between 4000 and 4500.

## 3. The runtime

- Each perspective (intake, engine, exhaust, interior) is a **track**; a track holds the
  loops; the game picks two neighbours, pitch-shifts each to the live rpm and crossfades.
  GT7's GTES does exactly this and adds **property curves**: a designer draws how intake
  volume/EQ should rise with throttle, how exhaust changes under load.
  (https://www.gtplanet.net/polyphony-digital-explains-how-gran-turismo-7-engine-sounds-work-reveals-lotus-evora-and-amg-one-20260925)
- **Load = a second axis.** Throttle drives: which load layer (on/off), intake level, EQ
  (brightness), and the event probability (pops only off-throttle).
- **Distance/occlusion/spatialization** turns one engine into a 3D source: level falls with
  distance, high frequencies die first, and the surround field is set by the camera.

## 4. The events (the "free" realism)

- **Turbo whistle:** a narrow band of noise/harmonics whose centre frequency follows
  turbine speed (roughly rpm × a large fixed ratio), level follows boost.
- **Blow-off / dump valve:** a short noise burst shaped by the pressure drop on lift.
- **Overrun pops and bangs:** random one-shots fired when throttle ≈ 0 and rpm is high;
  each is a tiny sample with a random pitch/level so it never repeats audibly.
- **Backfires on shift:** same idea, gated by the upshift event.
- **Intake "gulp":** a separate layer that only opens at high throttle.
These are the layers that make a car feel alive, and they are cheap — single samples.

## 5. The synthesis route (AES-style)

Instead of samples: spin a virtual crank, fire one exhaust pulse per cylinder at the right
crank angle, run the pulses through a simulated manifold and exhaust pipe (delay + resonance
per pipe length), and you get the engine's harmonic signature. Inputs: rpm + throttle.
Polyphony's AES slides: no sample waveforms, ~0.2 MB per sound, first shipped in GT6,
used in GT7 for Vision GT cars, race cars and **engine tune-ups**; cons — "artificial sound",
high CPU.
(https://s3.amazonaws.com/gran-turismo.com/pdi_publications/GDC_2024_GT7_SOUND.pdf)

Why studios reach for it: a tuned engine or a car that no longer exists has no recording, and
synthesis makes the *parts* change the sound structurally (cams change the pulse shape,
exhaust changes the pipe, turbo adds a turbine).

## 6. The maths you can hear

- Firing frequency: `f0 = rpm / 60 × cylinders / 2` (four-stroke).
  4-cyl at 6000 rpm = 200 Hz; 6-cyl at 6000 = 300 Hz; rotary fires differently again.
- Timbre = the harmonic stack above f0 plus noise; the pipe lengths decide which harmonics
  survive (that's why an inline-6 and a flat-6 sound different at the same rpm).
- Doubling rpm = one octave. That is why loops are recorded every 500 rpm: the pitch shift
  needed at the crossfade stays under a semitone-ish, where it is inaudible.
- GT4 recorded **in neutral at 1000 rpm steps** (Yamauchi, PitStop blog): no load, one
  capture per car. That is the ceiling of what our banks can be, and the reason a tuned GT4
  car cannot sound different without new layers or synthesis.

Sources gathered 2026-12-14.
