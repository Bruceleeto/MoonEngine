# DISH 2026-12-15 — macOS Vulkan (MoltenVK) crash → working Vulkan

Context: MoonEngine now builds and runs natively on Tofu (Mac mini M4, macOS 26.4, arm64) in
`~/moonengine/build-mac` (Ninja). OpenGL works (first GT4 pre-race grid rendered) but only ~29 fps
because Apple's OpenGL is a deprecated shim (CPU profile: render stage 34 ms, GPU ~1 ms).
`--renderer vulkan` starts on MoltenVK (`Vulkan startup preparation: ready=1 pipelines=15`,
`Vulkan geometry preparation: ... buffers`) and then **segfaults (exit 139) on the first presented
frame** — in menus too (`arcade TopRoot --pre-race ... --renderer vulkan` dies right after
`viewport: win=640x480 view=640x480`). Full log: `docs/PORT-APPLE-SILICON.md`.

Tofu access (from Cortex, key-based): `ssh orgolan@10.100.102.50`
- PATH: `export PATH=/opt/homebrew/bin:$PATH`
- sync: `rsync -a --delete --exclude build-linux --exclude build --exclude build-mac --exclude .git /home/or/moonengine/ orgolan@10.100.102.50:~/moonengine/`
- build: `ssh ... 'export PATH=/opt/homebrew/bin:$PATH; cd ~/moonengine && cmake --build build-mac --target MoonEngine -j8'`
- run (Vulkan): `ssh ... 'cd ~/moonengine/build-mac && export VK_DRIVER_FILES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json SDL_AUDIODRIVER=dummy && ./MoonEngine ../gt4.iso arcade TopRoot --pre-race --race-course tsukuba --race-car ka_01 --field-size 12 --no-config --window 640x480 --renderer vulkan --shot /tmp/vk1.png --shot-delay 5'`
  (EXIT=139 today. `libvulkan.dylib` in build-mac is a symlink to /opt/homebrew/lib/libMoltenVK.dylib.)
- lldb over ssh is refused ("cannot get permission to debug processes") — do NOT rely on it.

## R1 — SIGSEGV backtrace logger + fix the MoltenVK first-frame crash

1. Add a small fatal-signal logger (SIGSEGV/SIGBUS/SIGABRT) that writes
   `backtrace_symbols_fd()` (execinfo.h, works on macOS with CommandLineTools) to a file path from an
   env var (e.g. `MOON_CRASH_LOG`) or stderr, then re-raises. Wire it at startup on macOS/POSIX.
2. Rebuild on Tofu, run the Vulkan command above, read the backtrace from the log.
3. Fix the cause (it is in the Vulkan/SDL/MoltenVK path: suspect swapchain / semaphore / present /
   surface setup that assumes Linux/Windows drivers). Iterate: edit → rsync → build → run until
   `--renderer vulkan` renders the pre-race screen and writes a PNG without crashing.
4. Verify with `--bench-frames 400 --drive --ai-lab --ai-lab-all vanilla --race-course tsukuba --race-car r34_skyline_gtr_m_nur_02 --field-size 6 --window 2560x1440 --renderer vulkan` and report
   median ms + fps vs the OpenGL 34.4 ms.
5. MUST NOT break: Linux, Windows, Switch, Android builds; the OpenGL path; anything else. Guard
   macOS-only changes with `#ifdef __APPLE__` where they are platform-specific.

## Acceptance
- `--renderer vulkan` runs on Tofu without a crash, produces a PNG (or a bench line) in both menu and race.
- Doc `docs/PORT-APPLE-SILICON.md` gets a new section with the measured fps and the fix, committed.
