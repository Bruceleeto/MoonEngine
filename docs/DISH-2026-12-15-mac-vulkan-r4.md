# DISH 2026-12-15 R4 — Tofu Vulkan to 60 fps at 2560x1440, same picture

State: R3 (726aa68) took the Tofu Vulkan race bench from 25.9 ms to **20.24 ms (49.4 fps)** at
2560x1440 by packing the car-shadow map (R32_UINT gather) and skipping the scene colour blit.
wait_fence_ms 23.5 -> 18.1. Still GPU fragment-bound. R2/R3 commands and Tofu access are in
docs/DISH-2026-12-15-mac-vulkan-r3.md and docs/PORT-APPLE-SILICON.md.

Rules: resolution is sacred (no render-scale tricks, do not offer them); the picture must not change
(pixel-compare the frozen race frame and the pre-race shot before/after and report the diff count).

## R4 — from 20 ms to <16.6 ms (60 fps) without changing the image

1. Break the 18 ms GPU wait into passes first: add per-pass GPU time to `MOON_VK_STATS=1`
   (scene opaque, transparent/particles, car shadows, lamp shadow atlas, HUD, blits, present).
2. Attack the biggest pass with visual-identical changes. Not yet tried: overdraw on glass/particles
   and the sky, depth-prepass ordering, redundant full-res clears (do not clear what is fully
   overwritten), the HUD/UI full-res composite (is it redrawn every frame when unchanged?), the lamp
   shadow atlas format (same trick as the car map if it is float), MSAA `native` path checks, culling
   of offscreen draw calls.
3. Reject anything that changes pixels; record what was rejected and why.
4. Verify: race bench 2560x1440 Vulkan median, the pre-race + frozen-race pixel compare, Linux build,
   OpenGL bench unchanged, docs updated, numbers in the commit.

## Acceptance
- Median <= 16.6 ms at 2560x1440 on Tofu Vulkan, or a clear report of what the remaining cost is and
  which pass owns it (with the per-pass table) — either way the doc + commit carry the numbers.
