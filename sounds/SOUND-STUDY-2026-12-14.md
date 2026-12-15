# How racing games make engine sound — study notes (2026-12-14)

Question from the captain: "How do we artificially make this sound? What do racing game
companies do?" Notes for the tuning section of the Sound Lab.

## The two classic families

**1. Crossfaded loops (the workhorse).** The car is recorded holding steady RPM at
a series of points (every 500 rpm, every 250 rpm down low), and the game picks the
neighbouring loops, pitch-shifts each one to the exact rpm and crossfades between
them. Boom Library's primer: loops every ~500 rpm because beyond that the pitch
stretch becomes audible, 250 rpm crossfades, and the loop's real fundamental must be
measured (Loop f0 × 60 ÷ cylinders × 2 = exact rpm), otherwise the layers beat
against each other. Forza Motorsport 6 is entirely loop-based, recorded on a chassis
dyno at programmed rpm.
Source: https://www.boomlibrary.com/blog/the-car-engine-sound-primer-mike-caviezel/ ,
https://digital.copcomm.com/i/799350-march-2017/32

**2. Granular.** Record an acceleration ramp and a deceleration ramp (a single gear,
idle to redline, ~10 s) and cut them into grains of one firing cycle; at run time the
system concatenates/skips grains to follow the game's rpm. REV (Crankcase Audio) does
exactly this — it tracks the harmonic components and slices at individual piston
firings. Cheaper on assets (3 files), heavier on CPU.
Source: https://designingsound.org/2014/08/11/vehicle-engine-design-project-cars-forza-motorsport-5-and-rev/

**3. Physical synthesis (the modern third way).** Model the engine instead of
sampling it: fire a pulse per cylinder, run it through a simulated exhaust manifold
and pipes, let it resonate. Polyphony call theirs **AES**. GDC 2024 slide notes:
simulates the exhaust system, no sample waveforms, inputs are rpm + throttle, first
shipped in GT6 (2013), and in GT7 it is used for **Vision GT cars, race cars and
engine tune-ups**; memory ~0.2 MB per sound; cons = "artificial sound" and high CPU.
Source: https://s3.amazonaws.com/gran-turismo.com/pdi_publications/GDC_2024_GT7_SOUND.pdf

## What GT4 itself did (our base)

Yamauchi, on GT1–GT4 capture: the car was put in **neutral** and revved from idle to
**every 1,000 rpm mark and held**, with microphones inside, outside, in the engine bay.
"Multi sampled data was made in this way." He then admits the flaw: in neutral the
engine is under almost no load, so the recorded sound is not the sound of the car
driving. Horns up exactly what we measured in the disc: `normal*`/`turbo*` banks with
layers at rpm 1000, 2000 … 8000, each with min/max rpm, gain and pitch.
Source: https://traxion.gg/the-changing-sounds-of-gran-turismo/ (PitStop blog quote)

Consequence for us: a GT4 car has **one** capture per engine, no load variants, no
part variants. That is why a 400 hp NA build sounds like the stock car — it literally
is the same sample set. It is also why Forza's newer games say they are "not building
one car, we're building many versions of the same car" for audible upgrades.
Source: https://forza.net/news/in-the-garage-audio-discord-ama

## How GT7's loop system is wired (closest thing to what we could build)

GTES: each recording position (intake, engine bay, interior, exhaust) is a **track**;
a track holds loops at different rpm; the game pitch-shifts and crossfades by rpm;
each track runs through EQ/effects driven by **property curves** (throttle, load).
Sources: https://www.gtplanet.net/polyphony-digital-explains-how-gran-turismo-7-engine-sounds-work-reveals-lotus-evora-and-amg-one-20260925

## What "different" sounds like, physically

- Firing frequency = rpm / 60 × cylinders / 2 (four-stroke). 4-cyl at 6000 rpm ≈
  200 Hz fundamental; harmonics above it carry the timbre.
- **Load** changes the harmonic mix and level far more than rpm does (on-throttle vs
  off-throttle layers, intake rise, overrun crackle).
- **Turbo**: a whine whose pitch follows turbine speed (roughly rpm × a big ratio),
  plus a blow-off transient when the throttle closes.
- **NA tune / cams / exhaust**: shift harmonic emphasis and redline, add upper
  harmonics and rasp; a racing exhaust mostly removes low-mid damping.
- Layout (inline, V, flat, rotary) sets the pulse pattern and the manifold resonance.

## Options for Moon Engine (honest costs)

| option | what it is | pros | cons |
|---|---|---|---|
| A. GT4 samples + DSP | keep the bank, add per-part filter/EQ/distortion/exciter and extra noise layers | cheapest, stays 1:1, all in our mixer | parts beyond EQ still share the same timbre |
| B. GT4 samples + synthesized layers | add a turbo whine (noise → bandpass following rpm × ratio), blow-off, overrun pops, intake layer | big perceived change, small memory | needs tuning per engine type |
| C. AES-style synthesis | fire pulses through a pipe model from cylinders/layout/rpm/throttle | parts change the sound *structurally*; no new recordings; GT7 does exactly this for tuned cars | real DSP work, "artificial" risk, needs engine parameters (cylinders, layout, pipe lengths) |
| D. New recordings | record every part combo | best quality | impossible for us (licence + no cars) |

Recommendation: **A + B first** (the lab lets us hear each part immediately), keep
C on the table for engine swaps and for "tuned beyond GT4" builds, where a
synthesized layer is the only honest way to make a 700 hp R34 not sound like a 280 hp
one.

## What the tuning section of the lab needs

- Set the vanilla part rows the sound actually reads: ENGINE (`0x38`, soundNum +18),
  MUFFLER (`0xd0` +6 → normal0..3), TURBINE (`0xb0` +9 → turbo0..3) — see
  `src/app/race_audio.c:484-488`.
- Show the resulting bank table (S1 already prints it) and let the captain A/B any two
  builds on the same drive trace.
- Later: per-part DSP slots and synthesized layers wired to those same part rows.

Sources gathered 2026-12-14; all quotes above are from the linked pages.
