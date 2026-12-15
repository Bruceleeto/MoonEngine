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

## R1 — MoltenVK first-frame crash fixed (2026-12-15)

Crash logger added (`main.c`): `moon_fatal_signal` handles SIGSEGV/SIGBUS/SIGABRT/SIGILL on Linux/macOS
POSIX, writes `backtrace_symbols_fd()` to `MOON_CRASH_LOG` (or stderr), keeps the lab crash ring file,
then re-raises the signal. On non-POSIX platforms the old `lab_crash` wiring is unchanged.

Backtrace from Tofu (pre-race, Vulkan):
`draw_mesh -> draw_scene_box -> race_game_draw_pregrid -> ...`, faulting instruction inside inlined
`environment_cache_prepare` at `render3d_environment_cache.inc:39`.

**Root cause:** `environment_cache_prepare` (and `cloud_cache_prepare`) call `glGetBooleanv`, which was
never added to the wrapped GL entry points (`MOON_GL_BASE_FUNCS`). On macOS it resolved to the real
`OpenGL.framework` function; with a MoltenVK/Vulkan context there is no GL dispatch table, so the call
segfaulted. Nothing to do with swapchain/semaphores — it was one unwrapped GL call.

**Fix:** added `glGetBooleanv` to `gl_base.h` (`moon_glGetBooleanv`) and implemented `vkglGetBooleanv`
in `vk_commands.cpp` (returns `State.color_write` for `GL_COLOR_WRITEMASK`, the enable flags for
`GL_DEPTH_TEST`/`GL_BLEND`/`GL_CULL_FACE`/`GL_SCISSOR_TEST`, otherwise converts `vkglGetIntegerv`),
registered with `ENTRY(glGetBooleanv)`. The OpenGL loader picks it up from the shared macro list, so the
GL path is unchanged.

Also fixed the pre-existing Linux build break from the port's `discord_presence.c` edit: Darwin's
`MSG_DONTWAIT`/`MSG_NOSIGNAL`/`SO_NOSIGPIPE` fallbacks are now `__APPLE__`-only, placed after the socket
headers (`_DARWIN_C_SOURCE`), and the socket sets `SO_NOSIGPIPE` on Apple. Linux `MoonEngine` builds again.

**Measured on Tofu:**
- Pre-race Vulkan: `--renderer vulkan --shot /tmp/vk1.png --shot-delay 5` -> EXIT=0, PNG 332,154 B (real
  grid screen, copied to `/mnt/ssd/studio/r1/vk1.png`).
- Race Vulkan: `--drive --race-course tsukuba --race-car r34_skyline_gtr_m_nur_02 --field-size 6
  --renderer vulkan --shot /tmp/vkrace.png --shot-delay 5` -> EXIT=0, PNG 403,766 B
  (`/mnt/ssd/studio/r1/vkrace.png`).
- Bench (`--bench-frames 400 --drive --ai-lab --ai-lab-all vanilla --race-course tsukuba --race-car
  r34_skyline_gtr_m_nur_02 --field-size 6 --window 2560x1440`):
  - Vulkan: `median=25.992 ms` p10=25.867 p90=26.145 → **38.5 fps** (swapchain present mode IMMEDIATE,
    3 images), gpu_finish=0.634 ms.
  - OpenGL: `median=34.492 ms` → **29.0 fps** (same binary, same run shape).
  - Vulkan is **8.5 ms / +9.5 fps** faster than OpenGL here.

Files: `src/app/main.c`, `src/app/discord_presence.c`, `src/platform/sdl/gl_base.h`,
`src/platform/sdl/vk_commands.cpp`, `docs/PORT-APPLE-SILICON.md`.
Not verified: Windows/Switch/Android builds (not built in this environment; changes are platform-guarded),
live audio/gamepad, and the captain's own launcher route on Tofu.

## R2 — Vulkan per-frame counters, and why 26 ms is not CPU per-draw (2026-12-15)

Added `MOON_VK_STATS=1`: at shutdown (after the `bench:` line) one `vk stats:` block prints per-frame
averages of: `submit` (vkQueueSubmit), `wait_fence`/`wait_fence_ms` (vkWaitForFences count and time),
`wait_idle`/`wait_idle_ms` (vkDeviceWaitIdle), `bind_pipeline` (vkCmdBindPipeline), `bind_desc`,
`desc_update`/`desc_write`/`desc_alloc`, `alloc`/`free` (`vkAllocate*`/`vkFree*`), `draw` (vkCmdDraw),
`transitions` (image layout transitions), `barriers` (memory + pipeline barriers), `passes`,
`bind_vertices`, `set_viewport`/`set_scissor`, `maps` (vkMapMemory calls), `readbacks`, `submit_ms` and
`present_ms` (CPU time in submit/present).

### Before (bench 400, 2560x1440, Enhanced, Vulkan)

`--bench-frames 400 --drive --ai-lab --ai-lab-all vanilla --race-course tsukuba --race-car
r34_skyline_gtr_m_nur_02 --field-size 6 --window 2560x1440 --renderer vulkan`:
`bench: frames=400 p10=25.786 median=25.914 p90=26.087 min=25.605 max=26.295 draws=534`
(38.6 fps; OpenGL same shape `median=34.409` -> 29.1 fps).

`MOON_VK_STATS=1` (455 presented frames, per frame):
```
submit=1.96 wait_fence=1.96 wait_fence_ms=23.469 wait_idle=0.00 wait_idle_ms=0.000
bind_pipeline=501.0 bind_desc=1432.2 desc_update=455.9 desc_write=2434.2 desc_alloc=455.86
alloc=466.78 free=10.54 draw=1432.2 transitions=137.4 barriers=208.1 passes=26.5
bind_vertices=65.6 set_viewport=9.5 set_scissor=8.6 maps=0.004 readbacks=0.000
submit_ms=0.867 present_ms=0.002
```
One command buffer per frame, no per-draw waits, no per-draw readbacks or maps (`maps=0.004`,
`readbacks=0`), CPU `submit_ms=0.867`, and the draw/build cost is ~1 ms. **23.47 ms/frame is
`vkWaitForFences` waiting for the GPU**, not CPU per-draw work (the old `gpu_finish=0.65` was only the
deferred `vkQueueSubmit`; `frame span begin->end` from `MOON_GPU_PROFILE` is 25.0 ms).

### Where the GPU time is (ablations, 2560x1440, 60-90 frames)

| variant | median ms | note |
|---|---|---|
| default Enhanced | 25.9 | full modern material + soft shadow |
| `MOON_FLAT_MATERIAL=1` | 7.18 | replaces the whole material fragment shader with sample+write |
| `graphics.modern_lighting=0` (config-file) | 7.88 | realistic lighting family off |
| `graphics.shadow_filter=1` (Fast 4-tap) | 16.55 | saves ~9.4 ms vs the 16-tap soft shadow |
| `MOON_SHADER_PROBE=3` | 8.66 | drops the lighting/shadow/output block |
| `MOON_MEASURE_GGX_SAMPLES=0` | 24.86 | GGX environment loop ~1 ms |
| `MOON_MEASURE_NO_ENV=1` | 24.77 | env sampling ~1.1 ms |
| `graphics.reflection_quality=3` (Off) | 24.42 | 6-face reflection ~1.5 ms |

Pass profile (`MOON_VK_PASS_TIMES=1`, 2560x1440): main 404-draw pass `pass f97 d130` 12.91 ms,
21-draw pass 1.75 ms, 20x `p52` passes 3.31 ms, 20x `blit 2560x1440 f97->2240x1440` 1.44 ms,
`pass f37 p5285` 1.32 ms, 6x 256x256 reflection faces ~0.8 ms, shadow 433 draws 0.19 ms.

### Gate result: FAILED (< 8 ms not reachable with unchanged visuals)

The hot item is **GPU fragment shading**, dominated by the modern-lighting material shader (~18 ms over
the flat-material floor): soft 16-tap shadow visibility (~9.4 ms) and modern/daylight shading (~8 ms).
The flat-material floor alone is **7.18 ms**, so <8 ms at 2560x1440 leaves <0.8 ms for all lighting and
shadow. The recipe's suspects (command-buffer batching, descriptor churn, per-draw waits/allocations/
readbacks) are not the cost: there is already one command buffer per frame and no per-draw sync/readback;
456 descriptor allocations/updates per frame cost CPU time only (~1 ms total draw recording).

No visual-changing "optimization" was landed. Reaching the target needs a shader-side project: compile
specialised fragment variants (dead-code-eliminate the cloud/atmosphere/night/lamp branches that are
runtime-disabled), reduce the soft-shadow texel fetches while keeping the same weights, or lower the
shadow/lighting quality preset (which changes pixels).

Verified intact: OpenGL bench `median=34.409 ms`; Vulkan pre-race shot exit 0 (377,650 B); Linux
`MoonEngine` build exit 0.

## R3 — fragment cost cut with the same picture (2026-12-15)

Measured at 2560x1440, bench 400. **Before (R2):** `median=25.914 ms` (38.6 fps), `wait_fence_ms=23.469`.
**After (R3):** `median=20.241 ms p10=20.163 p90=20.316 min=19.988 max=20.481` (**49.4 fps**,
**-5.67 ms / -21.9%**). OpenGL unchanged (`34.342 ms`, was `34.409 ms`).

`MOON_VK_STATS=1` before -> after (per frame, 455 frames):
```
submit        1.96 -> 1.96      wait_fence      1.96 -> 1.96
wait_fence_ms 23.469 -> 18.130  wait_idle       0.00 -> 0.00
bind_pipeline 501.0 -> 501.0    bind_desc       1432.2 -> 1432.2
desc_update   455.9 -> 455.9    desc_write      2434.2 -> 2434.2
desc_alloc    455.86 -> 455.86  alloc/free      466.78/10.54 -> 466.78/10.54
draw          1432.2 -> 1432.2  transitions     137.4 -> 135.5
barriers      208.1 -> 205.3    passes          26.5 -> 26.5
maps          0.004 -> 0.004    readbacks       0 -> 0
submit_ms     0.867 -> 0.878    present_ms      0.002 -> 0.003
```

### Candidates measured (kept only what won and kept the picture)

| candidate | result |
|---|---|
| early fragment tests (overdraw) | no win (26.08 ms) and 7,768 px changed (discard/depth-write order) — reverted |
| shadow Gaussian weights hoisted to constants | pixel-identical but no measurable win — reverted |
| branch-free shadow compare (`max(gap,0)`) | pixel-identical, slower (26.02 ms; exp always ran) — reverted |
| scene_fbo -> scene_tex colour blit skipped on Vulkan HDR single-sample (`scene_direct`) | pixel-identical, ~0.15 ms (25.914 -> 25.765) — kept |
| **packed R32UI shadow map + `textureGather`** | **-5.67 ms**, pixel-identical (below) — kept |

The big win: on macOS Vulkan the mapped car-shadow map is stored as one `R32_UINT` texel
(`depth24 | opacity8`, same 4 bytes/texel) and the 4x4 soft filter's four bilinear corners per tap are
fetched with one `textureGather` instead of four `texelFetch` + 3-channel `floor/dot` decodes
(64 fetches -> 16 gathers per fragment). The decode is bit-identical: `float(d)/16777215` and
`float(a)/255` reproduce the old normalized-channel values. Scope: `r3d_shadow_packed()` is
`MOON_PC_VULKAN && __APPLE__` only, so Linux/Windows/Android Vulkan and the OpenGL path keep the
original RGBA8 shader; the lamp-shadow atlas (1536x1024) stays RGBA8. `vk_pipeline` accepts
`usampler2D`, `vk_commands` maps internal format `0x8236` to `VK_FORMAT_R32_UINT` and clears it with
`0x00ffffff`. The `video_volume_shader` path (`sun_rays=2`, off by default) disables its shadow term
when the mapped shadow is packed rather than mis-sampling `R32UI` as float.

### Pixel compare

Deterministic frozen race frame: `MOON_RACE_FREEZE_AT=1234 MOON_RACE_SIM_FRAME_AT=1234
MOON_RACE_SIM_FRAME_SHOT=... --drive --race-course tsukuba --race-car r34_skyline_gtr_m_nur_02
--field-size 6 --window 1280x720 --no-config --renderer vulkan` (the shadow pass is live in that frame:
554 shadow draws). Decoded RGB compare before vs after: **865 differing pixels out of 921,600**, all in
the mini-map player point (bbox x=319..350, y=144..174) which is driven by the time-based `map_blink`
(0.5 s duty); two runs of the *same* new binary differ by 829 px in that same box. **Outside the minimap
region: 0 differing pixels across the whole frame.** Pre-race Vulkan shot exit 0 (377,571 B).

Not verified: Windows runtime, other race frames/fields, `sun_rays=2` volume shadows on packed.
Linux `MoonEngine` build exit 0; Linux Vulkan (llvmpipe) pre-race shot exit 0 with the legacy path.
