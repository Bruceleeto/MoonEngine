# R15 — is 24 phantoms the ceiling? No. Measured, then raised to 72.

Captain: *"are u sure 24 is the ceilling?"*

## What 24 was

`PHANTOM_SHARDS 4` — the field was spread over **four unchanged six-car
conductors** (`4 x 6 = 24`). Shard 0 is the historic phantom block at
`0x01d10000`; shards 1..3 sat in the 384 KB window between the phantom
scratch block (`0x01e70000`) and the physics scratch (`0x01ee0000`), each a
`0x20000` (128 KB) block. Three blocks fit that window exactly, so the build
had four conductors and refused a 25th phantom with a printed line.

## The measurement that decided it

Four independent 32 MiB race captures (`vulkan-race*.state`,
`vulkan-wet-reference.state`, `vulkan-replay-reference.state`): above
`0x01eeffe4` (the end of the engine's own scratch) **every byte to the top of
RAM is zero** — one run of `0x11001c` bytes = **1.06 MB free**. That is eight
more 128 KB shard blocks.

## What changed

- `PHANTOM_SHARDS` **4 -> 12**, capacity **72 phantoms** (field 78).
- Shards 4..11 live at `PHANTOM_TOP_BASE 0x01ef0000 + (s-4) * 0x20000`,
  guarded by a static assert that they stay inside RAM.
- The **start-grid table** was the next wall: the code authored the disc's six
  slots plus phantoms into a 512-byte buffer and refused `want * 16 > 0x200`
  (32 cars). Raised to `0x800` (128 cars), still inside the `0x10000`
  phantom-scratch block. This is what actually blocked fields past 32.

## Measured

- `--field-size 78` -> `race: field_size=78 official=6 phantoms=72`, 72
  `phantom grid slot:` lines authored (no refusal).
- A race at field 78 ran 150 s of wall time at 8x speed **without hanging**
  and reported `phantom draw: submitted=72 drawn=72`.
- Pre-race sheet with the same field renders (`/tmp/f78b.png`).

## What was not verified

- **Frame cost on real hardware.** The headless box renders with llvmpipe and
  `MOON_CPU_PROFILE`'s `update` stage reads 0.000 (physics is outside it), so
  no honest ms/frame figure exists yet. Baki, or any real GPU, decides whether
  72 is usable at 60 fps.
- A race **to the flag** with 72 phantoms (results, prize, championship rows).
- The 94-entry-record limit is above the 72-shard limit, so memory, not the
  entry table, is now the binding constraint (72 = 12 x 6).
