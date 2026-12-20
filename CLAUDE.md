# Moon Engine -> Dreamcast

## The goal

Port Moon Engine (a native C rewrite of Gran Turismo 4, USA SCUS-97328, that
reads the user's own disc image) to the **Sega Dreamcast**. The model to follow
is `/home/bruce/Downloads/iortcw`: one top-level Makefile, one executable,
`PLATFORM=linux` for the PC build and `PLATFORM=dc` for KallistiOS, a PVR
renderer, and an offline asset converter.

## Where things stand

- Build: `make -j8` -> `build/linux/MoonEngine` (Linux, SDL2 + OpenGL), a
  32-bit (-m32, SSE2 maths) build by default like the Dreamcast; `M32=0`
  gives a 64-bit one in `build/linux-64`. Physics is bit-identical between
  them. 32-bit needs i386 SDL2/GL dev packages; without i386 libcurl it
  builds with `MOON_NO_CURL` (no update checks). `_FILE_OFFSET_BITS=64` is
  required for the 4 GB disc image. CMake,
  Android, the Vulkan renderer and the Switch build glue are gone.
- `make run` starts it on the disc image in `disc/` (git-ignored; never commit
  it, never read or copy game data into the repo).
- `make assets` fills `pc/` (git-ignored) from the disc image: `pc/dc`
  converted by `gt4_dcmesh`, `pc/vol` and `pc/root` the files read as they are
  (`gt4_extract.c`). Converters read the disc image itself, so originals never
  land in `pc/` (the user's rule, as in iortcw). What nothing can use yet stays
  on the disc, listed in `left_out[]` (gt4_extract.c) and printed by every run:
  movies, music, voices, sounds. When one gets a converter, move it.
  `pc/vol/car` has only each car's driver position (`driver_only`), for the
  licence scene. From empty it takes 25 min and makes 2.6 GB. pvrtex's VQ is
  not repeatable: a few textures differ from run to run.
  `V_CRS`, `V_CAR`... in the Makefile are versions: raise one when its
  converter's output changes and that kind is made again. Any failure stops it;
  last, `gt4_dcmesh --check` compares with the disc and the texture cache goes.
  `disc/` is the clean room, never written. `pc/user` and `pc/shots` are never
  touched by it. The PC's game (`make run`) runs from the disc image.
- The window is forced to 640x480 windowed at startup (`src/app/main.c`, after
  `video_settings_resolve_native`), the Dreamcast's output size.
- Movies are off unless `make MOVIES=1` (libav from `tools/build_libav.sh linux`).
- `src/platform/sdl/vk_stubs.c` stands in for the removed Vulkan code.
- Physics memory (`phys_mem.c`): no PS2 addresses any more, neither the 32 MB
  image nor the page table after it. The race, conductor + cars, entries and the
  course's runway are plain allocations (`gt4_mem_new`, owned by the
  `gt4_race_run`); the links in them are real pointers in 32-bit words, so
  `GT4_F32(p)` and friends just dereference, and `gt4_ptr`/`memcpy` are safe.
  Fields are still byte offsets (`CAR_*`, `ENTRY_*`, `WORLD_*`), not C structs.
  Both targets are 32-bit; `M32=0` allocates below 4 GB and links `-no-pie`.
- The game's constant tables are `gt4_tab`: `GT4_TUNE(off)`, `GT4_WORK(off)`,
  `GT4_FIXED(GT4_FIX_x + off)`. `phys_mem.c` alone knows where they are in the
  disc's CORE.GT4. Menu sums that run beside a race put them aside
  (`gt4_tables_push`/`pop`). Session and world kinds are enums (`phys.h`). What
  the original did and this does not calls `gt4_unsupported`: the race stops.
- Checked bit-identical to the old physics (2026-12-19): race, Time Trial, split,
  phantoms, events, missions, all 119 licences, career, ratings, engine swap.
  25% fewer instructions a step. Watch the 0x20-byte wear record in an entry:
  its +0x14 is the "no wear" flag.
- Stack: `make dc STACK=1` lists the largest functions and the deepest chain of
  calls (`tools/stack_use.py`, GCC's `-fcallgraph-info=su`); the profiler and a
  scripted `heap` line show the most really used (135 KB, menus and a race). The
  game's thread has 384 KB (`DC_STACK_BYTES`, `dc_compat.h`).
- Tools: `-DMOON_RAM_CHECK` aborts on an access below 0x10000 (a null link); ASan
  sees every object's end. Measure with `perf stat -e instructions:u` (wall time
  is noisy), 1 vs 3001 ticks.
- `fesetround(FE_TOWARDZERO)` toggles remain in ~25 non-physics files.
- Dreamcast: `make dc` (sources KOS's environ.sh) -> `gt4.elf` in the
  repo root, beside `pc/`, read as `/pc` through dcload. It races the
  default field (`src/core/race_default_field.h`, shared with the PC's
  `--race-course`) with a chase camera: `src/platform/dc/dc_render.c` draws
  courses and cars converted by `make assets` (`tools/assets/gt4_dcmesh.c`,
  format `dcm.h`: strips, cull groups, twiddled RGB565 textures) from
  `pc/dc/`. Flycast: 60 fps on open track, ~20 at the grid (60k vertices);
  VRAM full (textures fall back to average colour until VQ). Physics 2.6 ms. LTO is off (sh-elf GCC 15 dies in
  reload on the physics), `ai_decision.c` is built at -O1 for the same reason,
  `dc_compat.h` gives `fesetround` via FPSCR. KOS's `-ffast-math` is still on.
- `make dc` builds the real game (src/app's game files on `platform.h`;
  launcher/studio/wizard/updater left out with `#ifndef MOON_DC`). The menus
  work in Flycast (32 MB) from the title to the arcade car select:
  `dc_video.c` draws 2D on the PVR (one TR list, autosort off, submission
  order), `dc_input.c` is the pad and clock, `dc_platform.c` runs main on a
  384 KB-stack thread, data `/pc`, player's files `/pc/user/` (dcload has no
  mkdir: the Makefile makes the folders). Still do-nothing stubs in
  `dc_stubs.c`: sound, movies and parts of
  race_view (split screen, mirrors, Photo Travel, car icons). sh-elf GCC ICE: `MOON_DC_NO_OPT` on the functions that
  hit it. `make dc-race` still builds the drawn race (`main_dc.c`).
- Dreamcast menu memory: `make assets` writes `pc/dc/ui` (menu images as VQ in
  copies of their packages, `gt4_dcmesh --ui`), `pc/root/CORE.BIN` (the
  physics' tables are read from it by `phys_mem.c`) and `pc/root/CORE.TAB` (the core's tables,
  `GT4_CORE_TABLES`). Only package indexes stay in RAM (`gpb_open_index`);
  menu textures not drawn lately lose their VRAM and load again. Car select
  uses ~12 MB of heap, a race ~21 MB. Images of up to 16 colours (the fonts)
  are 4-bit textures, equal ones shared; decoded font pixels are freed once
  uploaded (`gt4_font_uploaded`). `make dc MEMTRACE=1` builds
  `build/dc-64/gt4_mem.elf` (copy it to the repo root to run it): a
  scripted `<ms> heap` line lists who holds the heap.
- Dreamcast fonts: a face's letters and their black outlines (two images) are one
  4-bit texture seen through two palettes (`plat_texture_create_pair`,
  `dc_video.c`), and a face with every European letter keeps those the USA disc's
  text uses (`keep_wanted`, `font.c`; the others are drawn without their accent;
  127 is the dash of a time not set). A race: 602 -> 165 KB of VRAM. The track
  keeps no copies in RAM where 800 KB are free once it is loaded (`fits`,
  `dc_render.c`; the HUD and pause menu take 710): Tsukuba's heap 10.7 -> 8.9 MB,
  146 KB of VRAM left. What else the HUD holds and seldom draws: steering wheel picture 128 KB,
  13 sets of dial numbers 104 (a car uses 2), dials' ground 96 (16-bit).
- Dreamcast race: `race_game.c` unchanged over `dc_race_view.c`, which loads
  `pc/dc/crs/<course>.dcm` and `pc/dc/car/<label>[_z1|_z2].dcm` (made for every
  course and car by `make assets`; `DC_COURSES="tsukuba"` for some) and draws
  with `dc_render.c`. One PVR frame: the 3D's opaque and cut-out lists, then
  the translucent list, left open for the 2D (`dc_video_take_lists`: nothing
  2D may be drawn before the scene). Not drawn: driver, leaves, pit
  crew, assist lines, ghost cars.
- Dreamcast wet road and spray (`draw_picture`, `draw_sheen`, `draw_smoke` in
  `dc_render.c`; `dcm_sheen` in `dcm.h`): the mirrored scenery is drawn into a
  small picture in a PVR scene of its own before the frame's
  (`pvr_scene_begin_rtt`; so the frame's scene begins late,
  `dc_video_begin_scene`), the mask set's alpha is added to the frame's alpha
  in the translucent list, and the picture goes on by it (DESTALPHA). About 90
  courses have one; `tsukuba_wet` is the only wet one and mixes (0x54) instead
  of adding. The PC's looks brighter: it blends in linear light, the Dreamcast
  as the GS did. Layers that keep no depth are marked (`DCM_STRIP_NO_DEPTH`):
  they float over the road and hid the mask. Smoke is the course's own texture
  and `race_smoke.c`'s quads.
- Dreamcast menu cars: `dc_showroom.c` (the PC's `showroom.c` rewritten): room
  and reflection maps from `pc/dc/menu/studio<n>.dcm` (`gt4_dcmesh --studio`),
  cars from `pc/dc/car`. They are drawn into the 2D's open translucent list
  (`dc_video_scene`), so each header is retagged for that list (a header naming
  another list blanks the whole frame) and floor shadows sit at one depth
  (`flat_z`). Not done: the
  floor's mirror image. In the simulator `DCSIM_DRAW=<frame>`
  prints what a frame sends, and far-off vertices are reported.
- Dreamcast wheels and wings: `pc/dc/wheel`, `pc/dc/wing/<label>.dcm`
  (`gt4_dcmesh --fitted`, all 1180 in 4 s), shared by every car and scaled on
  by `dc_car_fit` (`dcm_fit` in `dcm.h`, after a car file's header). A car's
  own rims (`DCM_RIM`) and what of its body goes when a wing is on
  (`DCM_STOCK`/`DCM_MOUNT`) are parts of their own. Races ask through
  `race_view_set_film_parts`, menus through `showroom_set_wheel/wing`. Script
  lines `<ms> wheel <label>` and `<ms> wing <label>` put them on every car.
  Placement checked equal to the PC's on 91 cars.
- Dreamcast paints: `pc/dc/car/<label>.pnt` (`gt4_dcmesh --paint`, `dcm.h`)
  holds what each colour changes: textures, materials, vertex colours; the few
  paints with another shape are whole files, `<label>[_z<n>]_c<colour>.dcm`.
  `dc_car_load` applies one while the car loads. `make assets` makes them once
  (slow; raise `V_PAINT` to redo them). Don't run Flycast meanwhile:
  it slows down and scripted presses go astray.
- `make dcsim` (after `make dc`): the Dreamcast's own code as a 32-bit Linux
  program on a simulated heap and VRAM, after iortcw's DCSIM
  (`src/platform/dcsim/`); draws nothing, its clock is its own, so title to race
  takes ~5 s. `DCSIM_DIR=<dir> DCSIM_MEGS=32 build/dcsim/MoonEngine /pc` reads
  `<dir>/shots/menu.txt` and keeps its saves in `<dir>/user`; a scripted `heap`
  line writes `<dir>/heap<n>.txt`, listed by `tools/dcsim.py`. Use it, and gdb
  on it, before Flycast. The Arcade menu is closed while a race runs
  (`menu_arcade_park`): race from the menus 21 MB of heap, 28 at worst on the
  way back.
- Dreamcast drawing (`draw_set`, `dc_render.c`): a strip's vertices go through
  the matrix unit (ftrv, focal in the matrix) only when it is drawn in that pass,
  1/z by fsrra, and straight into the store queue (direct render, `emit`,
  `send32`; the simulator's `pvr_dr_target` sends each to `pvr_prim`). libm
  goes through sh4zam in every Dreamcast file (`dc_compat.h`). Tsukuba's start
  in Flycast: 215 -> 169 ms a frame. `DRAW_SECTIONS 1` times transform, light
  and send apart, a timer read each per strip: it slows the frame and shifts
  the simulator's clock (2 us a read). Le Mans (`dc-render-research-main`) does
  ~30-44 instructions a vertex in one pass; cars here are ~10x that.
- Dreamcast runs (`runs_build`, `draw_runs`, `dc_render.c`; 2026-12-20): a set
  loaded whole is drawn as runs, a group's strips of one look (`dc_look`, one header
  each) within 30 m, ball-tested, sent by `dc_fast_strip.s`'s run loop (the screen
  centre folded into the matrix, the strip's end in bit 15 of the colour index, short
  u, v made at load: bit 14); `run_clip` cuts at the near plane. Streamed sets
  (`dc_shapes.c`) still go strip by strip, and Tsukuba streams. Tried and dropped:
  Shine-style blocks of 128 points projected once, strips as 8-byte corners (in git
  history only as an idea): Tsukuba has 1.56 corners a point (lone quads), so it was
  slower. Console, Tsukuba, cars off: with only the opaque list ~57-60 fps, 43-48 at
  the worst stretch, PVR 10-13 ms (most 19.5); everything drawn 29-42 fps, PVR 15-22.
  The PVR is over budget on opaque alone there.
- Dreamcast sampler (`dc_sample.c`): d-pad up twice, quickly (or `<ms> sample`):
  TMU1 at 4000 Hz for 5 s, (pc, pr) to `pc/shots/samples.bin`;
  `python3 tools/dc_samples.py [samples.bin] [gt4.elf]` lists time by function,
  callers and lines (its ms assume 30 fps). `alive:` lines give the PVR's render and
  take-in times (`pvr_get_stats`).
- Dreamcast profiler (`dc_prof.c`, from iortcw): d-pad down twice, quickly, or
  a scripted `<ms> prof`. Frame graph, time by section, vertices and texture
  loads, RAM (and how far over 16 MB) and VRAM. Sections are the `SWP_` marks
  (`platform/switch_profile.h`, nothing on the PC); they nest, each counts only
  its own time. The clock is KOS's timer: Flycast has no performance counters.
  First look, Tsukuba in Flycast: drawing cars 65% of the frame, track 14-18%,
  physics about 15%.
- `make viewer` (http://localhost:8766, `tools/viewer/`, plain WebGL2, no
  libraries): any track or car, the disc's original beside the converted file,
  one camera; difference view, wireframe, the game's own visibility lists, what
  is in view in triangles and vertex KB, a click shows a surface's texture on
  both sides. `#crs/tsukuba@x,y,z,yaw,pitch` opens a spot. Originals come from
  `gt4_dcmesh --view` (`write_view`), kept in `build/linux/viewer`. Its picture
  is not the PVR's: no fog, road shine or reflections, plain light on cars.
  What comes next for it is under To do. "From above (5)" (`top.js`,
  `#top/tsukuba@900`): a car goes round and every triangle is green (sent), blue
  (on the game's list, outside the camera) or grey (not on its list), by the same
  tests as `dc_render.c` (keep the two alike), with the vertex buffer estimated.
  Two ideas to try there (`ideas.js`), not in the game: "Load only what is near"
  (the track's shapes in RAM only around the car; dark is not loaded) and "Find
  what is hidden" (the graphics card looks from all along the road; orange is sent
  today but never shows). Nurburgring: 9.5 MB of shapes down to 1.3 loaded;
  hidden pieces are 45% of Assisi's vertex buffer, 23% of Nurburgring's, 2% of
  Tsukuba's, on average.
  The runway's `path` points are the track's two edges and the pit lane, not a
  driving line: the car goes between them.
- Cars in plain colours (the user's idea; `plain_sets` in `gt4_dcmesh.c`,
  `DCM_STRIP_PAINTED`), every car since `V_CAR` 3. Triangle by triangle: where no
  small part (4x4 texels, 6 cm at most) of its picture is further than 12 of 255
  (`PLAIN_LIMIT`) from colours in its corners, in all of the car's paints, it has
  those and no texture; with holes it keeps the shape alone, in white
  (`TEX_MASK`). So handles, vents, seams and badges stay. A reflection on such a
  triangle is in the same strip (the map as texture, the paint as the PVR's offset
  colour, `painted_map`). What the others show of their pictures is cut out and
  packed into pages (`pack_pictures`, six ways tried, the cheapest kept; a picture
  stays apart where that is no smaller). `<label>_z<n>.plain` in the texture cache
  holds the choice for the paints' run: raise `PLAIN_VERSION` with any change to
  `plain_decide`. All 722 cars: textures 189 -> 145 KB a car (Prius race car 689 ->
  163; about 110 cars gain nothing, 12 grew, by 16% at most), vertices 8% fewer,
  `pc/dc/car` 1.57 -> 1.38 GB, 18 min on 6 threads with the paints. The default six
  were at 24 (per texture) before and lost vents and door lines; they have them
  back for a vertex buffer of at most 2194 KB at Tsukuba (was 2113, and 2336
  before any of this), still no texture swaps. The viewer's "Plain colours (6)" is
  the first try, per texture: not what the converter does.
- `node tools/viewer/to_glb.js <track> <dir>`: a track as .glb (track, far, sky)
  and its driving line, for other engines. Game data: never into a repo.
  DMS-Engine's `examples/tsukuba` flies it.
- Menu tests without a hand on the pad: `pc/shots/menu.txt` with lines
  `<ms> shot`, `<ms> key <keycode>`, `<ms> quit`, `0 wait <page>` (a page as the log
  names it, or `race`; later times count from there), `<ms> until <page>`
  (presses Return every <ms> until then) (`run_script`, dc_video.c).
  `pc/shots/args.txt` adds the PC's options: `--skip-intro --drive
  --race-course tsukuba --race-car ka_01` goes straight into a race.
  Shots need `-config config:rend.EmulateFramebuffer=yes`.

## Build layout (Makefile)

- Source lists live in the Makefile: `APP`, `CORE`, `PLATFORM_SRC`,
  `PHYSICS_SRC`, `MINIZ`, `SH4ZAM`.
- Physics runs on plain floats; sqrt and trig go through sh4zam
  (`third_party/sh4zam`, a git submodule; SW back-end on PC, SH4 asm on DC).
  The PS2 integer float model is gone except `disc_replay.c`'s demo cipher,
  which needs exact PS2 math (`third_party/ps2float`).
- `gt4_sinf`/`gt4_cosf` were swapped upstream (the old "sinf" returned the
  cosine); every caller was renamed, so they now mean what they say.
- `gt4_sat()` (phys.h) clamps inf back to +-FLT_MAX where the code relies on
  the PS2 FPU saturating (the -FLT_MAX "no ground" sentinel).
- `make bench`: headless 6-car physics timing. 2026-12-18: 1015 us/step with
  the PS2 float model -> ~47 us/step native + sh4zam (x86, -O3).
- `tools/embed_bin.py` embeds the logos, FSR shaders and the optional
  `assets/wall.bpack`; `tools/configure_update.py` writes `launcher_release.h`.
- miniz is in `third_party/miniz`.
- Build logs are in `build-logs/` (git-ignored).

## Dreamcast constraints to design for

- 16 MB main RAM, 8 MB VRAM, 2 MB sound RAM; SH-4 at 200 MHz (fast single
  float, weak double). GT4 was built for 32 MB + 4 MB VRAM.
- The game reads a 4 GB+ DVD image at run time: that cannot ship on a GD-ROM.
  The Dreamcast build needs converted, downsized assets (PVR/VQ textures,
  simpler meshes, ADPCM audio) made offline on the PC, as iortcw does.
- No OpenGL 3.3 / shaders: the renderer must target the PVR (KOS pvr API or
  GLdc).

## Renderer findings (2026-12-18)

- No VU emulation at run time: `src/core/model.c` decodes the PS2 VIF/VU1
  packets (unpack, STROW/STMOD, fixed point) once at load into triangles.
- The VU1 vertex programs were rewritten as the GLSL vertex shader in
  `src/platform/sdl/render3d.c` (~298-410): transform, bone skinning (20),
  morphs, 3 fixed lights + up to 4 scene lights with specular, sphere-map
  reflection UVs, fog, min/max clamps. On the Dreamcast all of that moves to
  the SH4 (the PVR only rasterises).
- The mesh format is the real problem: unindexed triangle soup, 19 floats per
  vertex = 228 bytes per triangle. Tsukuba is 129,554 triangles = ~30 MB for
  the course mesh alone. The PS2 data was compact fixed-point strips, which is
  close to what the PVR wants; the decoder throws that away.
- Plan: do not port render3d.c. Build the PVR path from model.c's decoder,
  keeping strips and compact formats, converted offline (like iortcw). Most
  course geometry is unlit (vertex colour only), so it is just a transform
  (sh4zam XMTRX); the cars are what get lit. Use the squared N.H specular
  (the shader's `u_lvertex` path), not `pow()`.
- Clamps: `shz_fminf`/`shz_fmaxf` are ternaries (compare + branch on SH4).
  Branchless: `max(0,d) = 0.5f*(d + fabsf(d))`,
  `max(a,b) = 0.5f*(a + b + fabsf(a - b))`; or saturate when packing ARGB8888.
  Physics clamps (a few dozen per car per step) don't matter; per-vertex
  lighting does.

## Dreamcast: what is in and what is not (2026-12-18, checked with dcsim)

The user's order: everything in and converted by `make assets` first, then RAM,
speed, and audio last.

- Courses: all 110 convert and race in 32 MB (a hard requirement: the PS2 had
  that; the goal is 16). Their files are packed (`DCM_PACKED`, `dcm.h`): 12-byte
  vertices on a grid of 1/256 m, colours in a table, groups of at most 250 m,
  strips remade where that is shorter (`pack_set`). `<course>.crs` beside each
  is the game's course file without its models, for the HUD and the physics
  (`gt4_vol_read_course`). Leaving a race frees its course before the menu
  loads (`race_game_drop_view`). Test with `tools/dc_race_sweep.sh`, which goes
  through the menus: they leave the heap in pieces, so a race started directly
  proves nothing (Nurburgring failed for want of one 8.6 MB block; vertices now
  load in 96 KB blocks, `read_blocks`). All 95 race courses pass; tightest:
  nurburgring, 27.6 of 29.4 MB. The SpecDB tables are shared (`spectables.c`).
- Course textures stream (`tex_need`, `dc_render.c`): where they and the HUD do
  not all fit, the course keeps copies in main RAM (Assisi +2.5 MB) and each
  goes into VRAM when drawn, the longest undrawn out; `close_gaps` repacks them
  as a frame begins when free VRAM is only in pieces. Nothing is shrunk (the
  user's wish). `DCSIM_TOUR=3 build/dcsim/MoonEngine` flies a lap and counts
  textures left out: 0 on 91 courses; the 4 testcourse_<n>m hang the tour.
  KOS's "texture heap probably corrupted" only means that a malloc found no
  room. ss_* are Photo Travel places, not races; ss_shibuya does not fit yet.
- A course's shapes are in RAM only round the car (`dc_shapes.c`, the user's idea):
  those the game's own lists name from 30 m behind it to 280 m ahead, read from the
  .dcm by a thread of their own into 256 KB segments (closed up when only gaps are
  left). What a frame draws and is not in yet is waited for: a hitch, never a hole.
  Small courses, where it saves under 15%, load whole as before. Simulator, raced
  directly, heap at most: Nurburgring 21.1 -> 13.6 MB, Assisi 18.6 -> 15.6, Suzuka
  14.0 -> 12.3, Tsukuba 11.8 -> 11.0.
- `<course>.vis` beside each .dcm (`gt4_hide`, `V_VIS`; format in `dcm.h`): what
  shows from where, found by drawing on the PC's graphics card from 48 places a
  step (10 m) all over the road; groups that never show are not sent. Only solid
  strips hide anything, a step has two steps each side too, and an eye off the road
  (replays) has the game's own list. `--test` looks from random places: at most 59
  of 4 million pixels lacked on the 5 courses tried. Gains little: 23% of the lists'
  vertices at Assisi, 2-7% on most. Vertex buffer with cars, at most: Assisi 4388 ->
  3956 KB, Tsukuba 2583 -> 2576. Missing or of another .dcm: the course loads whole.
  Simulator: `DCSIM_SHAPES=1` compares what is in RAM with the file. Not tested: the
  reading on a real GDEMU, replays.
- Short texture coordinates (`small_strips`, `dc_render.c`): u and v as two 16-bit
  floats, 20 bytes a vertex in the PVR's buffer instead of 24, only for strips no
  vertex of which is off by more than 1/8 texel (after moving it by whole repeats
  towards 0), and for a car's reflections where the strip lies in one half of the
  map. Decided as a strip is loaded; cut triangles go the long way. Vertex buffer
  with cars, at most (simulator): Tsukuba 2576 -> 2336 KB, Suzuka 2207 -> 1994,
  Hong Kong 2474 -> 2223, Assisi 3956 -> 3657.
- The menus' fonts in VRAM during a race are the HUD's and the pause menu's too
  (equal ones are shared): letting the menus' go gave back 17 KB at Tsukuba. Tried,
  not kept.
- Menus: every project's Root page opened one by one without a crash, GT mode's
  too; setting and photo_shoot need a garage car (the PC refuses as well) and
  are untested, as is a whole career (buy, tune, race, save).

### Not done yet (2026-12-19)

- Not drawn in a race: driver (do this first, it is always in view), pit crew,
  leaves, exhaust flames, hot brakes, ghost cars, assist (racing) line, mirror,
  split screen, race car icons, blurred wheels.
- Not drawn in the menus: the showroom floor's mirror image.
- Not converted by `make assets`: drivers and pit crew (pc/vol/character, pit),
  effect textures other than smoke, race car icons, photo places, movies,
  music, voices, sounds.
- Not working: Photo Travel (ss_shibuya does not fit in 32 MB either), movies,
  sound (stubs; the user wants it last).
- Not tested: a whole career (buy, tune, race, save), the setting and
  photo_shoot pages (need a garage car), bought wheels and wings in a race,
  dry tyre smoke on screen, the road's sheen by eye beyond tsukuba_wet and
  route5, anything on a real Dreamcast.
- RAM (2026-12-19), program 2.9 MB + heap: Tsukuba loaded directly in Flycast
  14.7 MB, 1.3 under 16 (was 2.8 over). Simulator heap from the menus: Tsukuba
  11.4, Nurburgring 19.9 (6.8 over). Compare only like with like: Flycast shows up
  to 0.8 more than the simulator. Tsukuba's heap: track and cars 7, physics 0.5,
  replay 0.45 (doubles after 4 min), menus 1.3.
  `menus_rest` (main_support.inc) frees the menus' dead script objects and car
  tables and every spec table (`gt4_spec_tables_rest`) before a course loads and
  as driving starts; they load again when asked for (a pit stop, the menus).
  The script VM's `ah_gc` waits for 20000 objects: use `ah_collect` to free now.
  Loading peaks matter as much: started directly at 16 MB, Tsukuba failed on a HUD
  font (1.5 MB to decode); now 0.3 over what driving needs, and it runs in Flycast
  at 16 MB (`-config config:Dreamcast.RamMod32MB=no`). `DCSIM_PEAK=<KB>` writes a
  heap file the first time the simulator's heap is that full; `DCSIM_MEGS=16`.
  Still over 16: the menus themselves, 13.9 MB of heap at most before a race.
  The target is a GDEMU, about 3 MB/s (the user): no stutter while driving, loads
  in the background.
- Real Dreamcast (first tries 2026-12-19, dcload-ip, BBA): it stood still after
  "touch overlay", where `pc/vol` was walked: 3 questions to the PC for each of 5319
  files. Now `pc/vol.lst` (`tools/assets/file_list.py`, written by `make dc` and
  `make assets`) is read instead; the console says `files: 5488 in /pc/vol`.
  That was it: it starts on the console now (the user). No misaligned accesses: the
  simulator built with `-fsanitize=alignment`, startup, menus and races.
- Then it crashed loading a race (`evict`, a broken `next`): KOS writes a
  `pvr_poly_hdr_t` with `movca.l`, and one not on a 32-byte line loses the fields
  beside it on a real SH4, not in Flycast. Whatever holds one is allocated with
  `dc_calloc32` (`dc_compat.h`), never calloc; the simulator aborts on one that is
  not. That crash is gone on the console. `DCSIM_SPOIL=1` fills freed memory with
  rubbish, to find what still uses it. A crash on the console:
  `sh-elf-addr2line -f -i -p -e gt4.elf <PC> <PR>`, with the ELF that crashed.
- `tools/dc_race_sweep.sh` now and then reports a course BAD, exit 124, stuck in
  the arcade's SettingPopup (a scripted press goes astray, old builds too): run
  that course again.
- After all that: RAM towards 16 MB, speed, then audio (see To do).

## To do

- Viewer, later (the user's plan): click a surface, pick its texture's format
  and size by hand, saved to a list (.json/.txt) in git that `make assets`
  reads, keyed by the original image's hash (the viewer shows it as id), so one
  choice covers every car and track with that image. Today `gt4_dcmesh` decides
  all by itself (`use_texture`). VQ, 16-bit and size need only the converter;
  PAL8 also needs palettes in `dc_render.c`. Perhaps also: vis boxes drawn over
  a track from above, and cars and tracks redone with DMS-Engine's fast loops.
- Viewer, to look into: in the difference view at Tsukuba's grid the trees and
  fence on the right differ; conversion or the viewer's cut-outs, not known.
- Dreamcast vertices: ~2.8 MB a frame at Tsukuba's grid (90k), but the PVR
  buffer was 1 MB. Flycast draws it all; a real Dreamcast would drop polygons.
  Needs distance culling and simpler far models; it is also why the grid runs
  at ~5 fps.
- Dreamcast: the PVR locks up after a while in a race (real console, 2026-12-19,
  Tsukuba without cars, at 109 s): the vertex buffer was full (1024 of 1024 KB,
  "param" out of memory 74 times), then its waits time out and the picture stands
  still while the race runs on at 60 steps/s. Fix it by needing less: fewer
  vertices and less VRAM. The user does not want a shorter draw distance or
  polygons skipped. Estimated need of a lap without cars: Tsukuba 1.6 MB,
  Nurburgring 2.3, Assisi 4.7. `dc_alive.h` prints "alive:" every 5 s (frames,
  race steps, PVR waits given up, vertex buffer, PVR errors) and "STUCK:" with
  addresses when no frame ends for 5 s (that one not seen working yet). On the
  console: about 10 fps.
  Done: the haze comes from the PVR's fog table (`haze_table`, `dc_render.c`), not
  an offset colour: 24 bytes a vertex in the buffer, not 28. Estimated by the
  viewer, a lap of Tsukuba without cars: 1472 KB at most (was 1694), over 1024 at
  28 of 167 spots (was 56). Next: 16-bit UVs where a strip's are small (20 bytes),
  then buffers of ~1.3 MB. The log's and profiler's "vertices KB" count the 32
  bytes sent, not what the buffer keeps.
- **To fix: one vertex buffer, for now** (2026-12-19, the user's choice, to get
  round the VRAM trouble). `dc_video.c` asks KOS for a single buffer of 2240 KB
  (`vbuf_doublebuf_disabled`, `DC_VERTEX_KB`) instead of two of 1 MB; textures
  keep 3712 KB (a KB of buffer takes two of them, until both halves of VRAM are
  even). It needs the user's KOS branch `pvr-single-vbuf-layout`
  (KallistiOS #1630). The price: the CPU cannot send a frame while the PVR draws
  the last, so the two times add up; that rules out 60 fps. Go back to two once
  frames need less. With cars, by the simulator: Tsukuba 2194 KB at most,
  Hong Kong 2081, Suzuka 1852, Nurburgring 1696: they fit. Assisi does not (3514,
  over in 42% of frames). What still overflows may still lock the PVR up.
  `DCSIM_PVR=1` prints each scene's need and free VRAM, `DCSIM_NO_CARS=1` leaves
  the cars out (Tsukuba 1256). VRAM free a few seconds into a race says little:
  a lap loads the rest of the track's textures.
- Dreamcast VRAM in a race from the menus: ~4.1 of 4.18 MB, so one 128x605
  menu texture may not fit in the race, nor a few arcade menu images while the
  race closes ("no VRAM" in the log; depends on the rivals' cars).
- Dreamcast car reflections: one map baked at the grid serves the whole
  course (dark shape in rear windows, lit windows at night). Idea: bake ~48
  maps of 64x64 (2x2 rays a texel) at even distances along the runway's
  driving line (`gt4_course.path`), ~3.5 KB each as VQ with mipmaps; each car
  finds its two nearest by projecting onto the line and draws its reflection
  strips once per map, weighted, so they fade instead of popping. Wheels:
  nearest map only. Not the PC's way (six views a frame).
- Dreamcast car textures look banded and blotchy (the user's find: the F-150
  Lightning's blue paint in the arcade car select; the showroom's backdrop
  too). Suspected, not confirmed: the format. `gt4_dcmesh` sends everything
  through pvrtex as VQ over 16-bit colour (565, 1555 or 4444 as pvrtex picks;
  that truck: 25/17/11 of 53), which is 4-6 bits a channel plus block
  errors. Try palettes: 8-bit texels with ARGB8888 entries (the PVR is already
  set to them, `dc_video.c`), close to what the PS2 used. Compare one car
  first: VQ now, 16-bit without VQ, PAL8; that tells banding from VQ damage.
  Limits: 1024 palette entries in all, shared with the fonts' 4-bit banks, so
  four 256-colour palettes at most: share one per car, or keep PAL for paint
  and smooth gradients. PAL8 is 1 byte a texel, about 4x VQ (256x256: 64 KB
  against 18). Don't shrink textures to pay for it.
- Dreamcast kerbs fade to grey in the distance: mipmaps chosen too early,
  suspected, not confirmed; `mipmap_bias` in `strip_header` is the knob.
  Blurred wheel textures are not drawn.
- `fesetround` toggles in ~25 non-physics files; double hunt
  (`-Wdouble-promotion`); branchless clamps for per-vertex lighting.

## Rules

- Never add Claude attribution to commits or PRs.
- PVR effect references (the user's): `/home/bruce/Downloads/SH4DER-PVR-main`
  (`wiki/effects`, `wiki/errata`), `/home/bruce/Downloads/DMS-Engine`.
- `AGENTS.md` is inherited from the upstream project.
- `tests/` and `tools/c/` are not built by the Makefile (they belonged to the
  old CMake setup).
