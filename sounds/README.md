# sounds/ — the sound desk

All Moon Engine sound work lives here: the lab, the studies, the part design.

| file | what |
|---|---|
| `SOUND-LAB.md` | the lab spec: bench mode, drive mode, voice board, the tuning section |
| `SOUND-TURBO-STUDY.md` | turbo acoustics — intake breathing (`VRIUUUU` pull), `SUTUTUTU` surge, `PUSHH` blow-off, per-stage/per-kit signature |
| `SOUND-PARTS-DESIGN.md` | how our layers sit on top of GT4's banks and stay unique per engine |
| `SOUND-STUDY-2026-12-14.md` | how racing games make engine sound (dyno loops / granular / physical synthesis), and GT4's own limits |
| `SOUND-LESSON-how-they-make-it.md` | the recording session lesson: mics, capture list, editing math, load curves |

## Where the code is

- `src/app/sound_lab.c` / `sound_lab.h` — `--sound-bench` (headless WAV render: rev sweep, auto gears, manual shifts, gearbox clunk)
- `src/app/race_audio.c` — per-car banks (`--sound-banks <id>` dumps the folders), mixer, `MOON_SOUND_VARIANT` dev hook
- `tools/sound_lab.py` — the panel (stdlib HTTP on :8097): sliders, variants, auto/manual shift, bank report
- `tools/sound_lab_drive.sh` — drive mode: real race physics headless under Xvfb, mixer audio → WAV

## Rendered clips

Scratch renders land in `/mnt/ssd/studio/r18/` (bench sweeps, gear pulls, clunk, real-physics drive capture).

## Turbo vocabulary (the captain's words)

- **VRIUUUUUUU** — throttle held, intake scooping air (the inhale)
- **SUTUTUTUTU** — throttle lifted, air shoved back through the compressor (surge / flutter)
- **PUSHH** — throttle lifted with a blow-off valve: one sharp vented burst instead of flutter
