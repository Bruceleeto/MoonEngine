# The Sound Lab

Status: brainstormed 2026-12-14, not built.

Purpose: the captain is the ears; Caine has no way to listen. So the lab's job is
to make every sound state **visible** and every check **automatic**, and hand the
captain a place where he can drive the real engine and hear it at once.

## Hard rules

- **Headless**: no game window, no GPU, no audio device in the loop. The
  renderer is `render()` in `src/app/race_audio.c` writing into a buffer; the
  existing `SDL_AUDIODRIVER=disk` path already proved the sound card is not
  needed.
- **1:1 to driving a real car** in Drive mode: the same race physics
  (`race_run.c`), the same conductor, the same torque curve, gearbox and
  engine-braking, the same sound driver (`sound_driver.c`, `race_sound.c`).
  Nothing re-implemented for the lab.
- **Boss's ears, Caine's eyes**: anything the lab cannot print as a number or a
  table is not tested.

## Two modes

### Bench
No car, no track. Pick the car's banks (engine / road / exhaust folders, with the
muffler+turbo variant), set **rev** and **load** directly. Hear the layer
crossovers and see exactly which sample is sounding.

### Drive
The real physics stepped at 60 Hz with no frame drawn. Inputs are throttle,
brake, steer and gear — live or from a script (the scripted-key hook already
exists: `MOON_AI_LAB_KEYS`). RPM comes from the engine, not from a knob.

## What is on screen

1. **Voice board** — all 48 SPU voices: owner (car/engine layer, road, exhaust,
   tone, shot, ambient, music), sample, layer, rpm band, pitch, gain L/R, ADSR
   state, reverb send.
2. **Event log** — layer used / layer stopped / voice stolen / bank missing /
   clipping, with the frame they happened on.
3. **RPM / layer / pitch plot** next to the audio waveform.
4. **Audio** — the rendered WAV streamed to the page.

## Checks it runs per car

- every expected folder exists for the car's muffler+turbo variant
  (`normal0..3`, `turbo0..3`) — the stock R34 today reports **0 exhaust
  layers**, which would have been a red row;
- no gap in the layer map across the full rev range;
- pitch tracks RPM without a step at a layer change;
- no sample at the full-scale rail (clipping).

## Slices

| | what | proof |
|---|---|---|
| S1 | CLI bank report: `--sound-banks <car>` prints id, variant, per-folder layer counts and the rpm/gain table | text + exit code |
| S2 | Bench: `--sound-bench <car> <variant> <rpm> <load> <seconds> out.wav` | wav + voice dump |
| S3 | Local web page (served by the same exe, `--sound-lab`): sliders, voice board, event log, waveform | screenshot from the captain |
| S4 | Drive mode on the real physics with a scripted throttle/gear trace | same trace, two setups |
| S5 | A/B diff: stock vs turbo vs NA-tuned on one input trace | layer map diff |

## Implementation notes

- Bank loading already exists: `gt4_engine_bank_open_car` /
  `gt4_engine_bank_open` in `src/core/race_sound.c` (folder names at
  `race_sound.c:107`; variant from MUFFLER row +6 and TURBINE row +9, see
  `src/app/race_audio.c:484-488`).
- `MOON_SOUND_VARIANT=<0..7>` is a dev hook that forces the variant for car 0.
- UI: a stdlib HTTP server on 127.0.0.1 inside the exe; the page uses plain
  HTML/JS audio playback. No Electron, no Python dependency on the captain's box.
