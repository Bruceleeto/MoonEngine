# Apple Silicon (macOS arm64) port — working log

Goal: MoonEngine builds, launches and races natively on Tofu (Mac mini M4, macOS 26.4, 24 GB), and
Tofu becomes the testing workspace (hardware GPU instead of software rendering on Cortex).
Separate build tree: `~/moonengine/build-mac` on Tofu. Nothing here changes the Linux / Windows /
Switch / Android builds.

## Machine

- Tofu: `ssh orgolan@10.100.102.50`, arm64, macOS 26.4, Apple CommandLineTools clang.
- Deps installed on Tofu via brew (2026-12-15): `cmake`, `ninja`, `molten-vk`, `vulkan-headers`; python
  `pycparser==3.0`.
- Brew is NOT on the non-login PATH: prefix every remote command with
  `export PATH=/opt/homebrew/bin:$PATH`.

## Steps so far

1. **Sync**: `rsync -a --delete --exclude build-linux --exclude build --exclude build-mac --exclude .git
   /home/or/moonengine/ orgolan@10.100.102.50:~/moonengine/`
2. **Configure**: `cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release`
   - First run stopped at `cmake/ReplayMath.cmake:10` — needs `pycparser==3.0` (known fresh-configure
     requirement on every platform). Installed with
     `python3 -m pip install --user --break-system-packages pycparser==3.0`.
   - Second run: **configure OK** — SDL2 2.30.9 (FetchContent, static), MoltenVK/volk found, OpenGL.framework
     found, ffmpeg external. `CMAKE_EXIT=0`.
3. **First build** (`cmake --build build-mac --target MoonEngine -j8`): failed on ONE compile error:
   `src/app/discord_presence.c:484: use of undeclared identifier 'MSG_DONTWAIT'` (macOS has no MSG_DONTWAIT).
   - Fix: near `#include <fcntl.h>` in `discord_presence.c`:
     `#ifndef MSG_DONTWAIT / #define MSG_DONTWAIT 0 / #endif` — the socket is already set `O_NONBLOCK` at
     open (`dp_open`), so the flag is redundant.
4. **Second build**: all objects compiled; link failed with
   `ld: unknown options: --start-group --end-group` — Apple ld64 has no GNU rescan groups.
   - Fix in `CMakeLists.txt`: split the `MOON_CORE_STACK` / `MOON_SDL_STACK` block into
     `if(WIN32) … elseif(APPLE) plain list … else() --start-group … end` so the GNU flags are only used
     on GNU ld.
5. **Third build (2026-12-15 13:32 on Tofu): LINKS.** `BUILD_EXIT=0` → `build-mac/MoonEngine`,
   9,670,648 B, `Mach-O 64-bit executable arm64`, links only system frameworks (libSystem, libcurl,
   OpenGL, CoreVideo, Cocoa, IOKit, ForceFeedback, Carbon, CoreAudio, AudioToolbox, AVFoundation).
   ld warnings: duplicate `-lm`/miniz/moon_core/moon_physics/moon_platform_common (harmless).
6. **FIRST RUN ON TOFU (2026-12-15 13:34): IT RUNS.** `./MoonEngine ../gt4.iso --sound-bench 21609 4 1200 3000 1 /tmp/mac_bench.wav`
   → EXIT=0, read the ISO, 2560x1440 display, `renderer=opengl`, wrote a 192 KB WAV.
   `arcade TopRoot --pre-race --race-course tsukuba --race-car ka_01 --field-size 12 --no-config --window 640x480
   --shot /tmp/tofu1.png --shot-delay 6` → EXIT=0, 350,980 B PNG; the screen is the real GT4 Single Race
   pre-race grid (6 cars, Ford Ka selected, Tsukuba background) — verified by eye on the copied PNG
   (/mnt/ssd/studio/r19/tofu_apple_silicon_prerace.png). One console line:
   `UNSUPPORTED (log once): POSSIBLE ISSUE: unit 2 GLD_TEXTURE_INDEX_2D is unloadable...` (texture-unit warning,
   frame is intact).
   Paths: macOS user root = `~/.local/share/MoonEngine/MoonEngine/`, saves + Music in
   `~/Library/Application Support/MoonEngine/MoonEngine/`.
7. **Next: drive a race on Tofu.** Tofu has no GT4 ISO yet → copy from Cortex
   `/mnt/ssd/gt4/Gran Turismo 4 (USA) (v2.00).iso` to `~/moonengine/` (in progress), then launch:
   no-arg → studio launcher; `--drive --race-course tsukuba --race-car ...` etc. Then check the GPU
   (MoltenVK vs OpenGL), audio (CoreAudio via SDL), and take the first real screenshot on Tofu.

## Known pitfalls (keep adding)

- `export PATH=/opt/homebrew/bin:$PATH` for every ssh command (non-login shell).
- `--exclude build-mac` in rsync or the Tofu build tree is deleted mid-session.
- Fresh configure dirs always need `pycparser==3.0`; the old Linux `build-linux/` cache doesn't.
- Apple ld64: no `--start-group/--end-group`, no `MSG_DONTWAIT`.
- Native macOS arm64 binaries only build **on** macOS (SDK); Tofu is the builder.

## Next

- Get `MoonEngine` to link, run `--help`/no-arg launcher, screenshot via a window (Tofu has a real GPU).
- Then: Vulkan (MoltenVK) renderer on Tofu, audio (CoreAudio via SDL), gamepad, the GT4 ISO on Tofu.
- Document every new blocker here.

## First race + frame times on Tofu (2026-12-15)

`./MoonEngine ../gt4.iso --drive --ai-lab --ai-lab-all vanilla --race-course tsukuba --race-car r34_skyline_gtr_m_nur_02 --field-size 6 --window 1280x720 --bench-frames 900`
-> the race ran (`hud map: field=6 dots=6`), `bench: frames=900 p10=33.898 median=34.437 p90=34.720 min=33.522 max=35.073 draws=534 gpu_finish=1.094 gpu_first=0.947 gpu_last=0.894` -> **~29 fps, very steady**.

- Same numbers at `--window 2560x1440` and `--window 1280x720`, gpu_finish ~1 ms -> **not GPU-bound**; steady ~34 ms/frame = present/vsync cadence (30 Hz display mode / swapchain), not render work.
- `--renderer vulkan` -> `cannot open a window: Failed to load Vulkan Portability library` - SDL wants `libvulkan.dylib`; brew molten-vk gives `libMoltenVK.dylib` (+ ICD json). Next: link/symlink + `VK_ICD_FILENAMES` to try the Vulkan path on Metal.
- Console noise (harmless): `UNSUPPORTED (log once): POSSIBLE ISSUE: unit 2 GLD_TEXTURE_INDEX_2D is unloadable and bound to sampler type (Float)`.
