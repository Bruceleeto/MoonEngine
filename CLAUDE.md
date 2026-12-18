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
- Next: the user is working on the renderer.

## Build layout (Makefile)

- Source lists live in the Makefile: `APP`, `CORE`, `CORE_STRICT`,
  `PLATFORM_SRC`, `PLATFORM_STRICT`, `MINIZ`.
- `*_STRICT` files and all physics get `-ffp-contract=off -frounding-math`
  (PS2 float semantics; replays and demos depend on them).
- `tools/ps2_replay_float.py` (pycparser) rewrites `src/core/physics/*.c` and
  `src/core/logger.c` into `build/linux/gen/physics_math/{ps2,legacy,logger}`.
  Physics is always compiled from those generated files, never the originals.
- `tools/embed_bin.py` embeds the logos, FSR shaders and the optional
  `assets/wall.bpack`; `tools/configure_update.py` writes `launcher_release.h`.
- miniz is in `third_party/miniz`.
- Build logs and the old CMake `compile_commands.json` are in `build-logs/`
  (git-ignored).

## Dreamcast constraints to design for

- 16 MB main RAM, 8 MB VRAM, 2 MB sound RAM; SH-4 at 200 MHz (fast single
  float, weak double). GT4 was built for 32 MB + 4 MB VRAM.
- The game reads a 4 GB+ DVD image at run time: that cannot ship on a GD-ROM.
  The Dreamcast build needs converted, downsized assets (PVR/VQ textures,
  simpler meshes, ADPCM audio) made offline on the PC, as iortcw does.
- No OpenGL 3.3 / shaders: the renderer must target the PVR (KOS pvr API or
  GLdc).
- The exact PS2 float emulation costs CPU; it may have to give way to plain
  floats on the SH-4.

## Rules

- Never add Claude attribution to commits or PRs.
- `AGENTS.md` is inherited from the upstream project.
- `tests/` and `tools/c/` are not built by the Makefile (they belonged to the
  old CMake setup).
