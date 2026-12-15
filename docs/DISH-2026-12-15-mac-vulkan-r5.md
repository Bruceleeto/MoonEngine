# DISH 2026-12-15 R5 — Tofu Vulkan: use the R4 per-pass table, attack the top pass

State: R4 (42413f9) -> Tofu Vulkan race bench 2560x1440 median **19.14 ms (52.2 fps)**, from 20.24.
`MOON_VK_STATS=1` now prints per-pass GPU ms: scene, sky, sheen, car, car_shadow, lamp_shadow, reflect,
post, hud, blits, present, other. Still GPU fragment-bound; target 60 fps = 16.6 ms, same picture.
Rules: resolution sacred (no render-scale tricks, do not offer them), the picture must not change
(pixel compare frozen race frame + pre-race shot; only the blink dot may differ).

## R5 — cut the biggest remaining pass(es) with visual-identical changes

1. Run the per-pass table on Tofu at 2560x1440 (race bench 400) and write the table in the commit/doc.
2. Attack the top 1-2 passes. Candidates to inspect: the lamp shadow atlas (RGBA8, same
   pack/gather trick as the car map if its data allows), the reflect pass, post, hud (is it re-uploaded/
   redrawn when unchanged?), sky (full-res clear + gradient?), redundant clears, overdraw.
3. Reject anything that changes pixels; list rejected ideas and why.
4. Report median ms + per-pass table before/after, pixel-compare result, Linux build, OpenGL bench
   unchanged; update docs/PORT-APPLE-SILICON.md.

## Acceptance
- Measurable drop in median ms at 2560x1440 (towards 16.6), with the per-pass table and pixel compare
  recorded, or — if nothing visual-identical is left — the table naming what owns the remaining time.
