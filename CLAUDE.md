# Moon Engine -> Dreamcast

## The goal

Port Moon Engine (a native C rewrite of Gran Turismo 4, USA SCUS-97328, that
reads the user's own disc image) to the **Sega Dreamcast**. The model to follow
is `/home/bruce/Downloads/iortcw`: one top-level Makefile, one executable,
`PLATFORM=linux` for the PC build and `PLATFORM=dc` for KallistiOS, a PVR
renderer, and an offline asset converter.

## Where things stand

- Build: `make -j8` -> `build/linux/MoonEngine` (Linux, SDL2 + OpenGL). CMake,
  Android, the Vulkan renderer and the Switch build glue are gone.
- `make run` starts it on the disc image in `disc/` (git-ignored; never commit
  it, never read or copy game data into the repo).
- The window is forced to 640x480 windowed at startup (`src/app/main.c`, after
  `video_settings_resolve_native`), the Dreamcast's output size.
- Movies are off unless `make MOVIES=1` (libav from `tools/build_libav.sh linux`).
- `src/platform/sdl/vk_stubs.c` stands in for the removed Vulkan code.
- Physics state still lives in an emulated 32 MB PS2 RAM image
  (`gt4_phys_mem`, `race_run.c` RAM_SIZE, ~9000 `GT4_F32(addr)` accesses);
  must become real structs for the Dreamcast.
- `fesetround(FE_TOWARDZERO)` toggles remain in ~25 non-physics files.
- Next: the user is working on the renderer.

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

## Rules

- Never add Claude attribution to commits or PRs.
- `AGENTS.md` is inherited from the upstream project.
- `tests/` and `tools/c/` are not built by the Makefile (they belonged to the
  old CMake setup).
