# R14 — the pre-race sheet slides, and the old top strip is gone

Two changes on the captain's own route (launcher -> Arcade -> Single Race ->
the entry sheet), both visible in `r14_sheet.mp4`:

1. **The sheet scrolls continuously instead of stepping.** R13 rebound the six
   authored rows every 0.45 s and left their geometry alone, so the list
   changed a row at a time. R14 gives the authored row widgets a runtime
   vertical offset (`ui_widget.offset_y`) plus a runtime clip
   (`ui_widget.clip_box`) and moves all six as one strip: the text is rebound
   at whole-row crossings and the fraction of a row is the slide. Authored
   `x/y/w/h` and the disc project are still untouched.
2. **The old R9 top strip is removed.** `race_game_draw_pregrid_overlay` used
   to paint "Field: N cars - M extra" and the phantom names above the title.
   The sheet itself now carries every place (R13), so the strip was redundant.
   The function keeps only the license-menu dim it also owned.

## What changed

- `src/core/ui.h` — `offset_x/offset_y`, `clip_box[4]`, `has_clip_box` on
  `ui_widget` (runtime only; `calloc`-zero, copied by `ui_widget_copy`).
- `src/core/ui.c` — the frame is `parent + x + offset`, and a `clip_box` is
  intersected into the widget's clip (page space, so the mask does not move
  with the rows).
- `src/core/menu_quick.inc` — continuous position, one row per second drift,
  2 s hold at each end, manual glide (tau 0.06 s), rows bound at integer
  crossings, pitch and clip measured from the page's own `Grid1..Grid6`.
- `src/core/menu.c` — `quick_view_tick(m, seconds)` gets the frame's real
  seconds (no `clock()` / `timespec_get()`, so mingw links).
- `src/app/race_game_pregrid.inc` — the R9 panel draw is deleted.

## Measured

**(a) Six-car sheet untouched.** `MOON_UI_TREE` dump of `ArcadeRoot`, same
command as R13: 101 lines, `md5 49c6cbb2311c9a3e8c27808de1ad7236` — identical
to R13's recorded tree. The six-car path never sets an offset or a clip box.

**(b) The drift is continuous.** Field 12, `MOON_R13_TRACE`:

```
r13 t=2.977 tick: pos=0.967 row=0
r13 t=3.977 tick: pos=1.967 row=1
r13 t=6.977 tick: pos=4.967 row=4
r13 t=8.977 tick: pos=6.000 row=6   (top of the 2 s end hold)
r13 t=10.977 tick: pos=5.100 row=5  (returning)
```

The position is fractional between binds; a row's text is bound only when the
integer changes, and the offset carries the rest, so the strip moves on every
rendered frame. Frame-to-frame vertical shift inside the list measured 1-2 px
per rendered frame (headless X at ~18 fps), never a 32 px step.

**(c) The rows are cut by the list, not drawn over the page.** In
`/tmp/r14f3/160.png` (and `r14-clip160.png`) the top row is a sliver clipped at
the list's upper boundary, rows 3-7 are whole, the `Pos./Car/HP/kg/Tires`
headings are clean, and the top strip is absent from the whole clip.

**(d) Manual input glides.** Three `Down` key presses (xdotool, real key
events): `manual: delta=1 target=1 pos=0.00`, then `target=2 pos=0.98`, then
`target=3 pos=1.98`; the strip eases to each row, no snap, and the drift
resumes 3 s after the last key.

**(e) Both targets build.** `build-linux/MoonEngine` links;
`/mnt/ssd/moon-win-live/MoonEngine.exe` (mingw) links.

## R14c — the scroll mask is measured from the live rows (2026-12-14)

Captain, on the clip: *"Is that a bug?"* — **yes, it was.** The six rows were
rebound, but the runtime clip box was captured **once**, at the first bind,
before the disc's `.adc` laid the rows out. At that moment the widgets still
carried the mproject's default geometry, so the mask's left edge was 147
instead of 40 and it chopped the position column, the colour chip and the
first letters of every name (`"da Carol 360 Deluxe 62"`), with a hard edge
where the text resumed. It corrected itself whenever a later bind happened to
sample the settled layout, which is why some moments looked fine.

`quick_view_sync_geometry()` now samples the pitch and the clip from the live
`Grid1..Grid6` **every frame** (and the runtime tail follows Grid6). The six
rows and the tail share the same, correct mask.

Measured on the fixed build (field 12, 13 s capture at 30 fps): the position
column has ink in every drawn frame after the sheet appears (0 frames with
zero ink from 5 s to 13 s); the earlier build lost it for the first seconds.
Stills: `/mnt/ssd/studio/r14/r16-seven-rows.png` (places 2-7 whole, 8 partial);
clip: `/mnt/ssd/studio/r14/r16-sheet-fixed.gif`.

## What was not verified

- The Windows exe was **not run** (Baki is off); only its link was checked.
- The headless X server renders ~18 fps, so the 60 fps desktop cadence and
  sub-pixel text placement were not re-measured.
- The minimap marker cap (~9) and results board are unchanged.

## R14b — the incoming row is populated before it scrolls in

Captain: *"U need for the rows to spawn before they get scrolled to. Cause rn.
It scrolls down. Theres nothing in the row and then the row pops up."*

With only six widgets, the bottom slot is empty during the drift: the sixth
widget has moved up and the seventh place only arrives at the crossing. R14b
adds a **runtime seventh row**: `ui_widget_copy` of Grid3, named
`GridMoonRow`, appended to the page and parked one pitch below the sheet. It
is bound to place `offset+7`, so the next entry's background, number, name,
HP, kg and chip are already drawn while it enters.

- It is not disc data: the mproject still declares six rows, and the six-car
  page never creates it (tree md5 still `49c6cbb2…`, zero `GridMoonRow`
  lines). It is hidden by `menu_set_quick_race` when the viewport ends.
- The clone inherits Grid3's mproject defaults, not the script's layout: the
  first clone sat at `rect=437,344` while Grid6 was `40,312`, because the
  `.adc` positions the rows after entry. `quick_view_sync_tail()` copies
  Grid6's x/w/h/opacity/scale and `y + pitch` every frame, after which the
  tree reads `rect=40,344,560,32`.
- Proof frame `/mnt/ssd/studio/r14/r15-seven-rows.png` (field 12, mid-drift):
  positions 2-7 whole and position 8 partial at the bottom edge with its
  name and stats already readable. Clip `/mnt/ssd/studio/r14/r15-tail-in.gif`
  is that entry from the bottom edge.
- Untested: a GT Mode event sheet (prepared events never build phantoms, so
  this path stays Arcade/Free Run only).
