# R13 — the pre-race sheet scrolls through the whole field

The disc's `quick-arcade.mproject` declares exactly `Grid1..Grid6`. With
phantoms the sheet is now a viewport onto the merged classification: the same
six authored row widgets are rebound to places `offset+1..offset+6`, never
created, hidden, moved or restyled. The 12-car screen shows officials and
phantoms interleaved by true place.

## What changed

- `src/core/menu_quick.inc` — viewport state, row rebinding (`CarName`,
  `GridNumber` place, `PS`, `KG`, colour chip, player colour), the slow
  ping-pong auto-scroll and the manual takeover.
- `src/core/menu.c` / `menu.h` — real-second tick, wheel on the sheet, d-pad /
  stick up-down on the sheet, the setter the app calls.
- `src/app/main_session.inc` — the pre-race quick work is built from the merged
  classification when the live field is larger than six.
- `src/app/race_game.c` — `race_game_quick_results` reads the live
  `field_label` / `field_color` phantom identities, not only the prepared
  event's `last_desc` copy (ordinary Arcade starts leave `last_prepared` false).

Wheel and d-pad move the list one row per detent, clamp to the same ends and
cancel auto-scroll at once; auto-scroll resumes ~3 s after the last input from
where it stopped. No badges, arrows or scrollbar. The six-car field never
enters the path (`race_game_field_count(g) > MOON_CONDUCTOR_CARS`).

## Measured

Command used for every capture (Old = `HEAD` before this change, New = this
change, same disc / course / car / window):

```
xvfb-run -a build-linux/MoonEngine "Gran Turismo 4 (USA) (v2.00).iso" \
  arcade TopRoot --pre-race --race-course grandvalley_east --race-car ka_01 \
  --no-config --window 640x480 --shot tree.png --shot-delay 8
```

**(a) Six-car screen byte-identical.** The `MOON_UI_TREE` dump of the whole
`ArcadeRoot` (101 lines) is identical Old vs New,
`md5 49c6cbb2311c9a3e8c27808de1ad7236`; `R13-six-car-uitree.diff` is empty,
and the icon layer diff is 0 px. One full-frame pair (`tree_old.png` vs
`tree_new_final2.png`) is also byte-identical,
`md5 7b6caa987431aa701d9d85577e88b352`, `compare -metric AE` = 0. The frame
is not reproducible byte-for-byte across runs because the sheet's row panels
are translucent over a live pregrid camera, so the reproducible proof is the
identical authored UI tree plus the 0 px icon layer.

**(b) 12-car field (6 officials + 6 phantoms), Grand Valley East.**
`R13-auto12s.mp4` (12 s) shows the top hold (places 1..6 readable), the list
reaching the bottom (places 7..12, the first frame with every phantom name)
and returning (top row back to place 6). `top6.png` is the settled top hold;
`ret184.png` is the bottom hold. All six phantom labels are bound in the trace:
`carol_360_deluxe_62`, `_360_58`, `life_step_van_72`, `n360_67`,
`panda_super_ie_90`, `karmann_ghia_type1_1500_68`. Row changes in the trace:
`t=2.47, 3.94, 5.57, 7.04, 8.69, 10.23` (≈1.5–1.7 s per row), bottom hold,
then `t=12.82` returning.

**(c) Wheel mid-scroll.** `R13-wheel-stop.mp4` and the trace: auto row at
`t=2.44`; wheel at `t=3.913` moves `pos 2->1` and rebinds in the same call
(one frame), the next detents clamp at 0; no auto bind until `t=7.837`;
`r13 auto resume` at `t=7.574`, i.e. 3.24 s after the last detent.

**(d) No clipped row at rest.** Rows keep the authored 32 px `Grid` geometry;
`top6.png` and `ret184.png` show all six rows fully inside the sheet.

## Results board

Not scrolled. The board's geometry is the disc's `/menu/common/result.strb`
movie (`src/core/race_result.c:289`), drawn by `strb_draw`
(`race_result.c:455`); our callbacks only supply each row's text. The row
positions are authored in the disc movie, so it is disc-drawn and cannot be a
viewport without editing the disc's own movie.

## What was not verified

- The headless X server ran the scene at ~3 fps; the trace's row spacing is
  1.5–1.7 s of real time, but the 60 fps desktop cadence was not re-measured.
- GT Mode prepared events still take `field_size = d.cars`; that surface was
  not changed (R9 note). 18 cars remains blocked by R12.
- Numbers in the top R9 phantom panel still draw above the sheet; they are a
  separate surface from this viewport and were left untouched.
