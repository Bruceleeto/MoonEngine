# BAD APPLE on Moon Engine — the car wall

Boss's idea (2026-12-10): line cars up tight, use them as pixels, change colour per frame from the
Bad Apple video. This file is the honest build plan, with what already exists in the tree and what has
to be written.

## The one insight that makes this possible

**This is not a race.** Every hard wall in `moon-engine-phantom-field` (conductor arrays six deep,
the 7th phantom hangs, `PHANTOM_COND_SIZE` overflow, pair tables 6x6) is about *simulated* cars. A
car-pixel screen needs no physics, no AI, no conductor and no classification — it needs **N drawn
models at fixed positions**, which is the showroom's problem, not the race's. So we never touch
`race_limits.h` and we never spawn a phantom. The limit becomes draw cost, which is measurable.

## Bad Apple is monochrome — the colour problem is free

Two frames matter: black and white. So:

1. Load one car model once — `car_model_load(v, tables, code, choice)` (`src/platform/sdl/car_model.h:63`).
2. Upload it twice — `r3d_mesh_create(model)` (`src/platform/sdl/render3d.h:160`) — with the vertex
   colours baked white in one and black in the other (the renderer already supports re-tinting a mesh's
   vertex colours: `r3d_mesh_update_colours`, `render3d.h:176`).
3. Per frame, choosing a pixel's state = choosing *which mesh* to `r3d_draw` at that grid cell
   (`render3d.h:171`). No per-frame recolour, no shader work, no texture upload.

A grey "off" state is a third baked mesh if pure black reads badly on the ground.

## What already exists (verified in this tree, 2026-12-10)

| need | what's there |
|---|---|
| parked camera | `--cam-top-fixed <x> <z> <h>` → `race_game_set_ai_cam_top_fixed()` (`src/app/race_game.c:168`, parsed at `main.c:5393`) |
| draw one car mesh many times | `r3d_mesh_create` / `r3d_mesh_create_shared` (shared texture table = no duplicate uploads) |
| draw with an arbitrary transform | `r3d_draw(r3d_mesh*, const r3d_view*)` |
| model by car label | `car_model_load(...)` |
| capture frames | `--shot <path>` / `--shot-delay` |
| perf harness + counters | `--bench-throughput <s>`, `r3d_work_totals()` (draws/triangles/culled) |
| record video | `~/scripts/ai_lab_record.sh` (own Xvfb + ffmpeg x11grab) |

## Dishes, in order (each one gated)

### D1 — the wall exists, statically (1 evening)
New mode `--bapple-grid <cols> <rows> [--bapple-car <label>]`:
- load the model, create two meshes (white/black), build a `cols x rows` transform grid, centred on the
  parked camera, spacing = car length x 1.05 so they read as separate pixels;
- draw all of them every frame, no physics, no HUD;
- fixed output: `--shot` a PNG.
Gate: a PNG where I can count `cols x rows` cars, and `r3d_work_totals().draws` matches the grid size.

### D2 — cost curve (the real unknown)
Run `--bapple-grid` at 16x12 (192), 24x18 (432), 32x24 (768), 40x30 (1200) with `--bench-throughput` and
record fps, draws, triangles. Pick the resolution that holds a sensible frame rate (30 fps is
GT4-honest; 60 if it fits).
Gate: a table of resolution -> fps in `docs/`, and a chosen target written down. **No promises before
this table exists** — a car body is thousands of triangles, and 1200 of them may simply not fit.

### D3 — the frame player
- Pack format (little endian): magic, `cols`, `rows`, `fps`, `frame_count`, then per frame
  `cols*rows` bits (1 = white). 32x24 = 96 bytes/frame; 1 min at 15 fps ~ 86 KB — trivial.
- Engine side: one frame per fixed tick, index = frame counter; loop or hold last.
Gate: playing a hand-made test pattern (checkerboard -> half/half -> all white) shows correctly.

### D4 — the decoder (Cortex, Python)
- Input: Boss's own Bad Apple video file (local only — the song and video are not ours to ship; keep the
  source and the packed output out of git, same rule as game data).
- Steps: ffmpeg -> frames at `cols x rows` greyscale, threshold at ~50%, dither optional, pack to D3's
  format. 3 seconds of work per frame at most.
Gate: a text preview of frame 1 rendered as ASCII in the terminal matches the video's first frame.

### D5 — looks
- Ground plane black, shadows off (contrast), camera dead-flat top-down, cars nose-up in the grid
  (rotate 180 degrees so headlights read as the "on" pixel if that looks better).
- Optional: a second row of gaps so the "pixels" have a 2 px bezel, like a real LED wall.

## Known risks (say them now, not after)

1. **Draw cost** is the whole project's fate — D2 answers it in an evening.
2. **Model memory**: use `r3d_mesh_create_shared` so all instances share the texture table; vertex data
   is duplicated per tint only (2 copies, not N).
3. **Culling**: `r3d_totals.culled_groups` will tell us if the parked camera is culling the grid;
   the top-down camera may need its own near/far.
4. **Audio**: the engine has its own music path; simplest honest route is to record picture with
   `ai_lab_record.sh` and lay the track on afterwards with ffmpeg. Do not wire the song into the repo.

## Where it ships (repo law, not optional)

`AGENTS.md` says the Lab is a test bench and nothing may live only behind a flag, and that the captain's
front door is the studio room. So:

- **D1-D2 run behind `--bapple-grid`** — that is prototyping, allowed, because it is a test of draw cost.
- **D3 must be reachable from the studio room**: a BAD APPLE entry in the dock (or the MOD page, since the
  frames are content) that plays a packed file from the mods folder. Off by default, vanilla untouched,
  no Lab flag required to see it.
- The packed frame file is **content**, so it lives beside the other mods, not in the repo.

## What Boss should answer before D3/D5

- Which car is the pixel? (Same class as the Countach livery? A van gives a squarer pixel.)
- Target resolution: 16x12 (NES-nostalgic, cheap) or 32x24 (readable, needs the D2 table to say yes).
- Any audio in the final video, or picture only?
