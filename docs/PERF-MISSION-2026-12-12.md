# Perf mission — 2026-12-12

Captain's brief, verbatim: *"ur mission today. not even reaching frames. its optimizing the game as best as
possible on shiros hardware. no emulation allowed. and u are allowed to use pcsx2 if u need it for
measurement. to check how the ps2 does allat."*

## The rules of this loop

1. **The target is the best the engine can do on Shiro** (Panasonic Let's SV9, i5-10310U, Intel UHD 620,
   Windows, Vulkan only), not a number to report. Frame rate is the scoreboard, not the goal.
2. **The output of the game is the reference.** A change that moves a pixel does not ship, whatever it
   buys. Every perf claim carries a frame-hash or a measured pixel diff.
3. **Resolution is not a lever.** Captain's law: *"changing the render scale aka the internal resolution
   is not a solution to optimization."* `render_scale` / `scene_scale` are never offered as a fix.
4. **No emulation in the product.** PCSX2 is allowed as a measuring device, never as a runtime.
5. **Three runs, medians.** Shiro's single-run variance is ~20% and readings are bimodal; one run is an
   anecdote. Instrumentation runs are not timing runs.
6. A dead end is written down with its number. A reverted change stays in the ledger, not in the tree.

## The accounting so far (today)

| item | measured | status |
|---|---|---|
| DATE copy clipped to the group's rectangle | 6 cars 53 → 30 ms | shipped `4926b43` |
| destination-alpha skip (dirty flag) | 0 skips: every DATE draw writes alpha | reverted |
| early-Z / no-discard shader variant | 30.1 → 29.9 ms | reverted `c3c5000` |
| MSAA 4x (AA off vs on) | 30.1 vs 28.9 ms | not a cost, closed |
| 3D scene resolution 100 / 75 / 50 % | 28.8 / 19.4 / 13.4 ms | rejected by the captain, never to be offered again |
| material fragment shader vs flat probe | 28.5-28.9 vs 9.4-10.0 ms | **open: ~19 ms is per-fragment work** |

## Where the frame time sits (6 cars, Nürburgring, 150-frame frozen bench)

- sky dome ≈ 6 ms, far scenery ≈ 8 ms, cars ≈ 5 ms (1.1 ms each), world/road/decals ≈ 10 ms
- fragment shader ≈ 19 of 29 ms (the flat probe), so the shader is the single biggest block
- the DATE copy is ~4 ms at 6 cars now (was 24 ms)

## Queue

1. **Shader specialisation** (in the chef's hands): per-draw variants keyed on wrap mode, mip, nearest,
   alpha test, so the compiler folds the branches. Gate: identical frame hashes on Tsukuba and Nürburgring.
2. **Texture path**: the fragment shader does manual region/wrap arithmetic and four-texel bilinear by
   hand. PCSX2's equivalent does this with specialised samplers and pre-decoded textures; ours should
   fold the wrap mode into the sampler state and use hardware `texture()` wherever the semantics allow,
   with the same pixel gate.
3. **Reference pass with PCSX2** on Shiro (same GPU, mature renderer): what frame rate a known-good
   renderer gets at 2x native, and a GS frame dump to count the real draw/DATE/sky work the game asks for.

## How to measure (Shiro)

Bench: `C:\Users\Public\bench.ps1 -exe <exe> -tag <name> -field N -envs "A=1;B=2"` → appends to
`C:\Users\Public\band-results.txt`. Pixel gate: `px3.ps1` (frozen desktop shot) or the deterministic
`MOON_RACE_SIM_FRAME_SHOT` hash. All runs go through a scheduled task launcher (see the skill for the
space-in-path trap and the wscript-hidden trick).

## Result: material shader specialised per draw state (`ab29cc1`, MinGW fix `4e87165`)

Cortex's llvmpipe said 2%. Shiro says otherwise, which is exactly why the verdict comes from Shiro.

| config (6 cars, Nurburgring, 150 frames) | runs (ms) | median |
|---|---|---|
| before (uniform-branch shader) | 28.77 / 29.02 / 30.15 | 29.0 |
| after (per-state variants) | 14.86 / 23.22 / 23.12 / 21.81 / 21.88 / 23.39 | **22.5** |
| 1 car before / after | 26.23 / 20.16 | — |

So **29.0 -> 22.5 ms at six cars (34 -> 44 fps)** and 26.2 -> 20.2 ms with one car. Pixels: frozen
6-car captures differ from the parent by 0.044% and 0.0995%, both below the same-build control pair
(0.1155%), and the frame-0 hashes on Tsukuba and Nurburgring are identical to the parent. Identical
picture, as required.

Open item from this dish: the variants compile lazily, and one bench run carried a 1112 ms stall (first
use). Warm-up at load or during the race loading screen is a follow-up, not a licence to skip.

The draw counter wanders between runs (626-717, one outlier 156) both before and after; it is not a
stable number on this box and it is not what the frame is paying for.

## The hardware law (captain, 2026-12-12)

> "every optimization were doing right now has to work on every hardware ... im not trying to optimize the game specifically on shiro im trying to optimize the game in general while shiro is the test rabbit"

Shiro is the worst case, not the target. Every change must hold on any GPU:

1. **No vendor-specific product code.** A fast path that only one driver can run is allowed only behind a capability check, with the generic path kept intact and default. Framebuffer fetch is the example: it exists, it works on llvmpipe, Shiro's driver reports `raster_order=0`, so it stays a probe and never the default.
2. **Pixels identical everywhere.** The hash gate is per change, on at least two courses, and a change that only matches on one vendor is a bug.
3. **Speed verified on at least two real GPUs** (Shiro Intel UHD 620 = floor, Baki NVIDIA = the normal case). Faster on Intel and slower on NVIDIA is a regression, not a win.
4. **llvmpipe numbers never decide anything.** Cortex's CPU rasteriser read 2% where Shiro's real driver read 22% for the same commit, and it read reflections as free when they cost 31 ms. Cortex can attribute a cost; only real GPUs can price it.

## Dead end: DATE texture barrier equals the copy (Shiro, 2026-12-12)

`91c927a` adds `MOON_DATE_BARRIER=1`: instead of blitting the framebuffer into a copy texture, transition the colour image to SHADER_READ_ONLY and sample its existing view. Pixel gate passed on both courses (frame-0 hashes identical to the copy path), so it is exactly right - and exactly as fast as the copy, which means the copy was never the cost.

Shiro, UHD 620, Nurburgring, 6 cars, 150 frames, 3 runs each, nothing else running:

| path | runs (median ms) | mean |
|---|---|---|
| copy (default) | 21.80 / 23.48 / 23.35 | 22.88 |
| barrier | 22.64 / 22.68 / 23.59 | 22.97 |

Counters: `copies=0`, `barriers=6367-6371` per 150 frames = **42 barriers per frame**.

What this actually bought: the knowledge that the DATE cost is not the 5.9 MB traffic, it is the **pipeline drain**. Every barrier/DATE group forces the GPU to finish before it can continue - 42 times a frame - so the GPU sits idle between groups. PCSX2's race frame shows **0 barriers and 0 pass switches**, which is exactly the shape we lack.

First numbers from this bench were 34-35 ms and draws swung 262-437: PCSX2 was still running GT4 in the background, stealing the GPU. Captain caught it. Any bench on Shiro requires `pcsx2-qt` stopped first - written down so it cannot happen again.

Next lever therefore: **fewer drains, not fewer copies.** Batch DATE groups so a frame has a handful of transitions instead of 42, or find a way to keep destination alpha without ever leaving the pass.

## The coarse drain skip is dead; the unused varyings are worth 8% (Shiro, 2026-12-12)

`fd19346` counts avoidable DATE drains without changing behaviour: union the rectangles of every colour
write since the last drain, compare with the rectangle the next DATE group reads. Result over 150 frames:

```
date_skip: groups=960 fully=0 rect=0 keep=960   (steady state, 6 cars and 1 car alike)
```

**fully=0 rect=0.** A colour write always happened between DATE groups AND its union always overlaps the
next DATE rectangle - because the draws that invalidated the buffer are the same car's own body. Under a
bounding-union model no drain is avoidable. A finer representation (write-rectangle list or a screen tile
grid) is the only way this idea can speak; the coarse version is finished and must not be re-chased.

Then the no-varying pair (`MOON_SHADER_PROBE=5`, `5668cf0`), which Cortex priced at 1%, on Shiro
(6 cars, Nurburgring, 150 frames, three runs each):

| build | runs (median ms) | mean |
|---|---|---|
| current default | 22.25 / 21.93 / 22.54 | 22.24 |
| no v_material_* varyings | 19.31 / 20.95 / 21.13 | 20.46 |

**8% (44 -> 47 fps) for zero visual change**, on the preset Shiro actually runs (`material_shading=0`,
hash-identical on both courses: `a9f62457…` / `6e17b010…`). Third time today that llvmpipe inverted the
verdict (2% -> 22% on specialisation, 1% -> 8% here), which is why Cortex may attribute a cost but never
price one.

Being shipped as a real variant, gated on material shading being off, falling back to the full pair
wherever the reflection path could read those varyings.

## Shipped: the no-varying pair (955a094), and an unexplained fast state

`955a094` makes the no-varying material pair a real variant (same source, `#define`-driven), gated on
material shading being off, falling back wherever the reflection path could read the varyings.

Shiro, 6 cars, Nurburgring, 150 frames, three runs each, nothing else running:

| build | runs (median ms) | mean |
|---|---|---|
| before | 22.17 / 21.83 / 22.86 | 22.29 |
| shipped | (15.90) / 21.26 / 21.23 | 21.25 |

One run carried 158 draws and 15.9 ms; the other two sat at 653-654 draws and ~21.2 ms. The 158-draw run
is an outlier in the same family seen twice earlier today (156 and 261 draws with much lower times), so it
is not quoted as the result - but see below.

Pixel identity at the deterministic frame (`MOON_RACE_FREEZE_AT=0 MOON_RACE_SIM_FRAME_AT=0`), four runs,
one parent + three shipped builds:

```
3908c24e84688a4ea4430b8ac7176b895be05c9cc63c5d8bdaf48230a1e157af   (all four, 1719418 bytes)
```

**Day total on this frame: 29.0 ms -> 21.2 ms, 34 -> 47 fps, pixels unchanged.**

### The open lead: the 158-draw state

Three separate runs today (156, 261, 158 draws) each landed ~30% faster than the same build's normal
626-654-draw state, in the same binary and settings. In every one the pixels hashed identical on the runs
we captured. Either the engine sometimes merges the opaque batches across DATE boundaries without
changing the image - which would be another quarter of the frame - or those runs skipped a DATE refresh
that the frozen-frame hash happens not to catch. **Find out which before building anything on it:**
instrument the draw counter per frame and capture a hash from a run that reports <200 draws, with
`MOON_DATE_STATS=1` alongside to see the copies in the same run.

## Verdict: AMD local-read DATE is a renderer rebuild, not a DATE patch (2026-12-12)

Baki's RX 9070 XT reports `raster_order=0 dynamic_local_read=1`, so the framebuffer-fetch route that is dead
on Intel might live there. Feasibility check says **not as a scoped change**:

- The renderer is built entirely on classic `VkRenderPass` / `vkCmdBeginRenderPass`. Local read
  (`VK_KHR_dynamic_rendering_local_read`) requires **dynamic rendering** (`vkCmdBeginRendering`).
- Converting the scene pass touches 7 files: `vk_context.cpp` (device creation, `app.apiVersion` is pinned
  at 1.0 at :1323), `vk_pipeline.cpp`, `vk_commands.cpp` (the clear also begins a classic pass),
  `vk_internal.hpp`, `vk_recipes.cpp` (recipes keyed by `VkRenderPass`), `vk_render.h`, `render3d.c`.
- Highest risk: the pipeline cache/recipes encode classic render passes, so a mixed classic/dynamic tree is
  a correctness hazard, not just plumbing.

Cost/benefit call: it buys nothing on Shiro (the floor, no extension) and only helps discrete AMD/NVIDIA.
Under the hardware law - build for the weakest box - it is **parked**, recorded here so it is not
re-proposed as a quick win. Revisit only if the floor moves to a GPU that has the extension.

Baki numbers for the record, same settings as Shiro (Classic, AA 0, reflections off, 1920x1080 fullscreen,
6 cars, Nurburgring): **2.79 / 2.84 / 3.06 ms = ~330-360 fps**, which matches the November throughput bench
(315-330 fps) - so Baki is **CPU-bound**, not GPU-bound, and its frame is set by draw recording, not fill.

## The sky: two reorder attempts die, the shader becomes the suspect (2026-12-12)

Measured on Shiro first: `MOON_SKIP_SKYDOME=1` takes the 6-car Nürburgring frame from **20.1 ms to
9.1 / 10.3 ms** - the sky is half the frame. On Baki the same flag changes nothing (2.745 -> 2.776 ms),
because Baki is CPU-bound at ~340 fps; fill work only pays on the floor machine.

Sky geometry (`d028ebf`, `MOON_SKY_STATS`):

```
Nurburgring: groups=4 depthtest=4 depthwrite=4 blend=2 discard=4 entries=1 draws=6 triangles=180
Tsukuba:     groups=9 depthtest=9 depthwrite=3 blend=6 discard=3 entries=1 draws=2 triangles=294
```

So it is **one mesh, a handful of huge triangles**, not dozens of stacked shells. Two attempts to exploit
that both failed, and both were caught before shipping:

1. **`MOON_SKY_LAST=1`** (draw the dome after the world, depth-equal) - the dome sits at its authored ~40 m,
   not at far depth, so every fragment was rejected: Tsukuba changed **22.09%** of pixels (the sky
   vanished), Nürburgring happened to match. Stopped at the gate.
2. **`MOON_SKY_NEARFIRST=1`** (reorder opaque sky groups nearest-first so depth rejects the rest) - **inert**:
   the safe set is empty. Nürburgring has `discard=4` of 4 groups, Tsukuba has 6 blending + 3 discarding,
   so no group qualifies as "provably opaque, no discard". `sky_order: before == after` on both courses.
   Cortex bench confirms: 417/420 vs 420/421 ms.

Lesson: with **every** sky group carrying a discard, early-Z is disabled for the whole sky, so all those
full-screen triangles shade through the material program. The next question is not order, it is whether
that discard can ever reject anything - if it cannot, dropping it is pixel-safe and re-enables depth
rejection.

## Machine-state trap: Shiro lost half its speed at ~19:00 and it was not our code (2026-12-12)

The sky-discard change (`857865b`) measured 41-43 ms where the same frame read 20.1 ms at 18:00, so it was
reverted (`078c72f`). Then the **reverted** build measured 41.2 / 42.7 ms in the same session - i.e. the
regression was not in the commit at all. Every number on the box had roughly doubled:

| when | build | 6-car median |
|---|---|---|
| 18:00 | `nv.exe` (today's shipped build) | 20.1 ms |
| 19:24 | `sky.exe` (sky discard dropped) | 41.3 / 43.4 / 42.9 |
| 19:36 | `rev.exe` (revert, same tree as 18:00) | 41.5 / 42.8 |
| 19:41 | `rev.exe` after Defender exclusions | 41.2 / 42.7 |
| 19:45 | `rev.exe` on the High Performance plan | 44.9 / 43.6 |

Diagnosis so far: on AC power, battery 99%, thermal zone 26.9 C, CPU pinned at exactly **1706 MHz** (base
clock, never boosting), Defender had 361 s of CPU, 164 processes. Excluding the bench exes from Defender
changed nothing; switching the power plan changed nothing; a reboot was issued and the box came back with
**no logged-in desktop session** (explorer count 0), so `schtasks /it` benchmarks cannot run until someone
logs in.

Rules that follow, and they are hard-earned:
1. **Before any A/B on Shiro, read the machine state**: `CurrentClockSpeed`, whether the process count and
   Defender CPU look normal, and a warm-up run of a known build. A 2x shift in a *known* binary is a machine
   event, not a code event - check the control before blaming the change.
2. The flat probe moved with it (8.9 ms -> 13.0 ms), which is the tell: when instrumentation and default
   both slow by the same factor, stop debugging the renderer.
3. `schtasks /run /it` needs a logged-in interactive session. After a reboot with nobody logged in, every
   bench silently does nothing and the old results file stays on disk - check `.State` and `LastTaskResult`,
   not just that the file exists.

Re-test the sky-discard change on a healthy box; it is reverted until then, because "no evidence" is not
"shipped".

### Today's shipped state (end of 2026-12-12)

| commit | what | measured |
|---|---|---|
| `4926b43` | DATE copy clipped to the group rectangle | 6 cars 54.5 -> 30.1 ms |
| `ab29cc1` | material shader specialised per draw state | 29.0 -> 22.5 ms (Shiro) |
| `955a094` | no-varying material pair on the Classic preset | 22.3 -> 21.2 ms (Shiro), neutral on AMD |
| `078c72f` | revert of `857865b` (sky discard) - unproven | - |

Frame journey on Shiro today: **52.2 ms (19 fps) -> 21.2 ms (47 fps)** on the 6-car Nurburgring bench,
pixels hash-identical, at the same resolution. On Baki with the same settings: 2.79-3.06 ms (~330-360 fps),
CPU-bound.
