# DISH 2026-12-15 R2 — Vulkan on Tofu is CPU-bound per draw (26 ms for 534 draws)

State: Vulkan works on Tofu (R1, eeb5e49). Measured with `MOON_CPU_PROFILE=1` on the race bench:
`render=26.0 ms` at 640x480, 1280x720 AND 2560x1440 (identical — not pixels), `gpu_finish=0.65 ms`,
`present=0.002`, `wait=0`. IOAccelerator "Device Utilization %" = 92 while it runs.
534 draws -> ~48 µs per draw. Suspect: per-draw submit / pipeline bind / descriptor update / allocation /
readback in the Vulkan backend (`src/platform/sdl/vk_*.cpp`, `vk_pipeline.cpp`, the command backend),
or the render loop calling something synchronous each draw.

Tofu commands as in docs/DISH-2026-12-15-mac-vulkan.md:
- sync: `rsync -a --delete --exclude build-linux --exclude build --exclude build-mac --exclude .git /home/or/moonengine/ orgolan@10.100.102.50:~/moonengine/`
- build: `ssh orgolan@10.100.102.50 'export PATH=/opt/homebrew/bin:$PATH; cd ~/moonengine && cmake --build build-mac --target MoonEngine -j8'`
- bench: `ssh ... 'cd ~/moonengine/build-mac && export VK_DRIVER_FILES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json SDL_AUDIODRIVER=dummy MOON_CPU_PROFILE=1 && ./MoonEngine ../gt4.iso --drive --ai-lab --ai-lab-all vanilla --race-course tsukuba --race-car r34_skyline_gtr_m_nur_02 --field-size 6 --window 2560x1440 --renderer vulkan --bench-frames 300'`

## R2 — instrument the Vulkan frame, then cut the per-draw cost

1. Add a per-frame counter block (env `MOON_VK_STATS=1`, printed once at the end like the `bench:` line):
   vkQueueSubmit count, vkWaitForFences/vkDeviceWaitIdle count + time, vkCmdBindPipeline count,
   descriptor set writes/updates, vkAllocate*/vkFree* per frame, vkCmdDraw count, image/barrier
   transitions, per-draw `vkMapMemory` or readbacks.
2. Run on Tofu with that env, read the numbers, find what costs 48 µs per draw. Fix the hot item:
   batch draws into ONE command buffer per frame (if they are per-draw), cache/avoid descriptor
   updates, remove per-draw waits/allocations/readbacks, etc. Keep GPU/CPU sync to once per frame.
3. Re-measure with the same bench at 2560x1440: target median < 8 ms (>120 fps) on Vulkan; report
   before/after numbers and the counter table in docs/PORT-APPLE-SILICON.md.
4. MUST NOT regress: Linux / Windows / Switch / Android builds, OpenGL path, R1's crash logger and
   glGetBooleanv fix. macOS-only changes behind `#ifdef __APPLE__` where they are platform-specific.
   Do not change game visuals (a frame must still be the same picture; a screenshot hash/pixel sanity
   check via the existing shot flags is welcome).

## Acceptance
- `MOON_VK_STATS=1` prints the per-frame counters; commit lands a measurable speedup with the numbers
  in the commit message and in docs/PORT-APPLE-SILICON.md.
