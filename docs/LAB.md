# THE LAB — one test bench for Caine and Sanji

**Hard rule lives in `AGENTS.md`: the Lab is for testing only. The features are for the game.**
Nothing ships by living behind a Lab flag; a feature is done when the captain can reach it on his own route.

## What the Lab is

A single place where we run the game headless (Xvfb + llvmpipe on Cortex) and ask it questions. It is the
debugging surface for the two of us — not a mode for players and not a feature by itself.

## The tests (the AI is ONE of them)

| test | what it proves | how to run |
|---|---|---|
| `ai` | the AI decision layer produces sane, counted decisions | `--ai-lab` + `MOON_AI_LAB_TRACE=1` |
| `craft` | every overtake/defend/abort is logged with a reason | `MOON_CRAFT_LOG=<file>.jsonl`, read with `tools/moon_trace.py` |
| `phantom` | phantom spawn/pace/contact and whether officials see them | `MOON_PHANTOM_POS_TRACE=1`, `MOON_PHANTOM_SEE=1` |
| `engine` | torque/redline/sound identity of a car or a swap | `MOON_ENGINE_TRACE=1` (+ `--engine-swap`, `--engine-scale`) |
| `chime` | the lap-completion trigger fires, and the custom file loads | `MOON_LAP_CHIME_TRACE=1` |
| `bench` | frame cost and the GPU traffic behind it, on a repeatable scene | `--bench-frames N --drive --race-course <course> [--field-size N] [--bench-freeze]`, plus `MOON_VK_COUNTS=1` (draw/bind/barrier counts per 60 frames) and `MOON_CPU_PROFILE=1` (begin/draw/submit/fencewait/hud per frame) |
| `replay` | (planned) seek to frame N and re-trace | see `/mnt/ssd/moon-work/TRACE-HARNESS-PLAN.md` |

## Rules for a test in here

1. Every test prints numbers, never "looks right".
2. Every test has a failing case (off / zero / baseline) or it is not a test.
3. A test never changes vanilla behaviour when its flags are absent — proof: zero trace lines, zero writes.
4. A test proves the ENGINE, not the product. Product proof is the captain's route, with pixels.
5. Headless runs use a throwaway `XDG_DATA_HOME` (e.g. `/tmp/aitest`); anything the run must find (custom wav,
   options, save) has to be copied into THAT path, not the real prefs. This is the bug that made the lap chime
   fall back to its synth voice on 2026-12-07.

## Running a test (the shape that works)

```bash
Xvfb :99 -screen 0 1280x720x24 &
DISPLAY=:99 XDG_DATA_HOME=/tmp/aitest SDL_AUDIODRIVER=dummy \
  MOON_<TEST>_TRACE=1 ./build-linux/MoonEngine "<disc iso>" --renderer vulkan \
  --config-file /tmp/aitest/MoonEngine/MoonEngine/options.ini --window 1280x720 <test flags>
```

Capture with `ffmpeg -f x11grab` (see `~/.hermes/scripts/ai_lab_record.sh`), and keep the trace next to the clip.

## Adding a test

Add one row above, one trace env name, and one line in the commit body saying what it proves and what it does
not. If it needs a new flag, register the flag in the same table so nobody rediscovers it.

## The runner (`tools/lab_run.sh`)

One entry point, one throwaway `XDG_DATA_HOME` (`/tmp/lab-<test>-$$`), one
output directory (`/mnt/ssd/moon-work/lab/<test>-<UTC>/` with `run.log`,
`clip-on.mp4`, `clip-off.mp4`, `summary.txt`, and `craft.jsonl` for craft).
The real pref folder's `custom/`, `options.ini`, `launcher.ini`, `video.ini`
and `saves/` are copied in before launch; the log says
`lab: seeded custom/ from <src> (N files)`. This is the asset trap fix.

```bash
tools/lab_run.sh ai                  # --ai-lab-all hard; MOON_AI_LAB_TRACE
tools/lab_run.sh craft               # --ai-lab-all hard; MOON_CRAFT_LOG + moon_trace.py
LAB_SECONDS=20 tools/lab_run.sh phantom   # phantoms config; POS/SEE traces
tools/lab_run.sh engine              # MOON_ENGINE_TRACE
LAB_SECONDS=230 tools/lab_run.sh chime    # normal race, chime ON; needs two laps
tools/lab_run.sh replay              # planned stub, no engine run
```

Each run also does a 5 s feature-OFF pass into `off.log`; the summary says
`PASS: off-run clean` or `FAIL: off-run produced N lines`. The runner kills
the game and Xvfb by PID (never `pkill -f`). It exits non-zero if no race
activity appeared, or if the off pass produced the test's lines.

Measured 2026-12-07: `chime` run
`/mnt/ssd/moon-work/lab/chime-20261207T123651Z` seeded 2 custom files and
produced two `src=file` lines (`lap=2`, `lap=3`) with zero `src=synth`; the
off pass was clean. AI `.../ai-20261207T123608Z` 21 lines; craft
`.../craft-20261207T124117Z` 22 JSONL events (SEE 5, DECISION 12, ABORT 5);
phantom 8 lines; engine 7 lines; replay planned. None of these proves the
captain's route or pixels.

## Quick tools (flag-gated, inert without the flag)

| tool | flag | output |
|---|---|---|
| flag index | `--lab-list` | tests/camera/engine/traces lines, then exit |
| live watch | `--lab-watch <car|all> [--lab-watch-hz N] [--lab-watch-csv file]` | `watch:` stderr + CSV from the live model |
| fps | `--lab-fps [--lab-fps-overlay]` | `fps: p50=.. p95=.. p99=.. max=.. frames=N` |
| crash | `--lab-crash-test` | `moon-crash-<pid>-<utc>.txt` with signal, ring, backtrace |
| seek | `--lab-seek <frame> [--lab-seek-from <tape>]` | wall (see below) |

`--lab-fps` measured `p50=29.697 ms p95=34.145 p99=35.106 max=489.689 frames=119`
in the studio shot run. Without the flags no `watch:`, `fps:` or crash file is
written. The watch line carries `v`, target `OF(0x28)`, decision, reason, gap,
clear left/right, lap and course distance from the live model.

`--lab-seek` is walled: the replay tape is a forward command tape
(`race_game.c:1052` reads `g->tape_at`), with no saved frame index; a seek
would need a new format. The tool reports that wall and exits non-zero.

## Present mode — vsync removed (2026-12-07)

The `vsync` setting, `--vsync` flag, both menu rows and the SDL swap-interval call are gone.
Present mode now prefers `IMMEDIATE`, then `MAILBOX`, and only falls back to `FIFO` (logged)
when neither exists. On Shiro (UHD 620, Vulkan, 1600x900) `IMMEDIATE` measured 11.5 ms
median (86 fps) against FIFO's 45.6 ms (22 fps), with `vkAcquireNextImageKHR` alone blocking
32.9 ms. The lab keeps `MOON_VK_TIMING`, `MOON_VK_IMAGES`, `MOON_VK_NO_DEFER` and the
deferred-submission path for A/B.
