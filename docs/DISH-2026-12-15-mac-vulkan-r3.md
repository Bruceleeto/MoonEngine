# DISH 2026-12-15 R3 — GPU fragment cost on Tofu (Vulkan/MoltenVK), visual-identical wins only

State (R2, 385a27c): Vulkan on Tofu is **GPU fragment-bound** — 23.5 ms/frame waiting on the GPU fence,
CPU submit 0.87 ms, 1432 draws, 456 descriptor updates, one command buffer, 0 readbacks.
Ablations at 2560x1440: flat material 7.18 ms (floor), lighting off 7.88 ms, soft->fast shadow filter
16.55 ms, shader probe 8.66 ms. Gate: no visual-changing change landed.

Rules: **resolution is sacred** (no render-scale tricks, do not offer them), and **the picture must not
change** — verify with a pixel compare of the same shot before/after (use the existing `--shot`
flags on Tofu: `arcade TopRoot --pre-race --race-course tsukuba --race-car ka_01 --field-size 12
--no-config --window 640x480 --renderer vulkan --shot /tmp/x.png --shot-delay 5`, plus a race bench
shot; compare with `python3 tools/...` or md5 on decoded pixels; the pre-race shot is deterministic).

## R3 — find and remove the fragment cost without changing the picture

Priority candidates (measure each, keep only what wins and stays pixel-identical):
1. **The two full-res blits per frame** — known from earlier research (scene fbo -> scene_tex -> output,
   plus present). Merge or skip a blit on the Vulkan path; confirm identical output.
2. **Overdraw / draw order** — front-to-back sorting where safe, or a depth prepass, to stop shading
   hidden pixels.
3. **Shadow sampling** — the soft filter costs ~7 ms more than the fast one; look for an
   arithmetic-identical cheaper form (e.g. hoist per-pixel constants, fewer redundant taps,
   precompute the filter kernel, branch-free) that keeps the same picture.
4. **Bandwidth/format** — check the scene target format and whether any pass writes more channels than
   are read.
5. Anything else the `MOON_VK_STATS=1` counters point at.

Report: the counter table before/after, the pixel-compare result, and the new median ms/fps at
2560x1440 in docs/PORT-APPLE-SILICON.md + the commit message. Do not regress Linux/Windows/Switch/
Android or OpenGL; macOS-only bits behind `#ifdef __APPLE__`.

## Acceptance
- Measurable drop in median frame time on Tofu Vulkan at 2560x1440, with the shot compare showing
  the same pixels (say how it was checked) and numbers in the docs.
