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
