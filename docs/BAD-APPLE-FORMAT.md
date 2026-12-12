# BAD APPLE — car-wall frame format (`.bpack`)

One car = one pixel. The wall is monochrome, so a frame is one bit per car and a whole video
is tens of kilobytes. Producer: `tools/badapple_pack.py`. Consumer: the engine's car-wall player.

## Header (16 bytes, little endian)

| offset | type | field |
|---|---|---|
| 0 | char[4] | magic `BAPP` |
| 4 | u16 | version = 1 |
| 6 | u16 | cols |
| 8 | u16 | rows |
| 10 | u16 | fps (playback rate, not the source video's) |
| 12 | u32 | frame count |

## Frames

Immediately after the header: `frame_count` frames, back to back.
Each frame is `ceil(cols*rows/8)` bytes — a bit pack, **row-major from the top-left cell**,
`bit 0` (LSB) of the first byte is cell (0,0), `bit 7` is (7,0), byte 1 bit 0 is (8,0), and so on.
`1` = lit car (white), `0` = dark car.

Frame size is therefore fixed by `cols*rows`; a reader can seek to frame `n` at
`16 + n * ceil(cols*rows/8)` with no index — that is deliberate, so a seek is one multiply.

## Sizing guidance

| wall | cars | bytes/frame | 3-minute video at 15 fps |
|---|---|---|---|
| 16x12 | 192 | 24 | 65 KB |
| 24x18 | 432 | 54 | 146 KB |
| 32x24 | 768 | 96 | 259 KB |
| 40x30 | 1200 | 150 | 405 KB |

The wall resolution is decided by the engine's measured draw cost, not by the file size — the files
are always tiny. See `docs/BAD-APPLE-PLAN.md` for the cost ladder and `docs/BAD-APPLE-EASTER-EGG.md`
for where it can be triggered in the shipped game.

## Rules

- The **source video and the packed file are content**: the user's own file, kept beside the mods,
  never committed. `tools/badapple_pack.py` takes any video the user owns.
- Unknown `version` = refuse to play (print the version and stop); never guess a layout.
- `cols*rows` is bounded by the header fields (u16 each) and by the wall's own car limit; a reader
  that cannot build `cols*rows` cars must refuse rather than draw a partial wall.
