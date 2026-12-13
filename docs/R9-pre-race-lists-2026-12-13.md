# R9 — every pre-race list shows the phantoms

Captain's requirement, verbatim: *"What's also important that the phantom opponents will appear on the official
leaderboard before a race as well."*

Built against the merged classification the results board uses (`a243732`). Platform: Linux, `build-linux`,
`MoonEngine` target. Phantoms only exist where `race.field_size` reaches the race (Arcade and GT Mode Free
Run / Practice / Power & Speed); GT Mode career events never build them (see §2).

## 1. Step 1 — the screens measured before touching code

| Captain's name | Drawn at | Rows come from | Phantom today? |
|---|---|---|---|
| Arcade **entry/grid sheet** (`Pos / Car / HP / kg / Tires`) | authored `/projects/quick-arcade/quick-arcade.adc` loaded `menu.c:621`; fed by `quick_race_set` `main_session.inc:72` → `menu_set_quick_race` `:98`; rows read `numberOfEntries` `menu_quick.inc:1036` and `getGridCarName(i)` → `nat_quick_car` `menu_quick.inc:662`, backed by `quick_race.grid[]` | `menu_quick_race.grid` (official six + player) | **No** — six authored rows, see §3 |
| **Start screen / grid-order** (3D pre-grid scene + field panel) | `race_game_draw_pregrid` `race_game_pregrid.inc:256`, overlay `race_game_pregrid.inc:264`, reached when `driving==3` (`main_race_flow.inc:287`, `presentation_pregrid` `main.c:8433`, call `main.c:8646`) | was: `gt4_race_run_phantom_name` (names only) | **Yes before this change** — but names only, no place, no colour |
| GT Mode **event entry list** | `quick-event:RaceEventRoot` `main.c:7450`, rows from `race_game_quick_grid` `race_game.c:2734` → `menu_set_quick_race` `main.c:7443` | `menu_quick_race.grid` by `hud.grid_slot`, official six | **No, and none starts**: prepared events take `field_size = d.cars` (`race_game.c:1790`); `race.field_size` reaches the race only on the Arcade/Free-Run branch (`main.c:7607`), never the prepared event |
| **Custom Modes** elimination page | tile/panel `custom_modes.inc`; the race starts straight from `main.c:8205` | one `CarFace`, no competitor list | **No list exists** to wire |
| Time Trial | `quick-tt:TimeTrialRoot` (`main_support.inc:29`), `nothers = 0` `main.c:7518` | player + ghost only | **No phantoms start** |

So the only pre-race competitor **list the captain sees on his route** that can carry phantoms is the start
screen behind the grid sheet. The authored grid sheet is the one that cannot be extended (§3).

## 2. Step 2 — what was wired

The start-screen panel now reads the **same merged classification** as the results board:
`gt4_race_run_classification()` (`race_game_pregrid.inc:292`). For each entrant whose stable id is past the
official six it prints the classification **place**, the car's **name**, and a **colour chip** resolved with
`menu_car_paint` (`race_game_pregrid.inc:322`; `menu_quick.inc` paint table; an out-of-range paint falls back to
the model's default, which is what `model.c:1326` renders). The header states the count that actually starts.
The official six rows remain drawn by the authored sheet untouched.

The phantom label/colour the run was opened with are cached in `race_game` at start (`race_game.c:2138`), so the
panel works on the Arcade path too, where the "prepared" lineup snapshot is not kept.

## 3. The wall — the authored grid sheet cannot show >6

The sheet's rows are fixed widgets in the disc project. Feeding it seven entries (one phantom) fails:

```
$ MoonEngine disc.iso arcade TopRoot --pre-race --race-course tsukuba --race-car ka_01 \
    --field-size 7 --no-config --shot /tmp/x.png --shot-delay 3
script: _tmp_quick-arcade.ad:52: undefined 'Grid7' in ArcadeRoot
menu: /projects/quick-arcade/quick-arcade.adc stopped with an error
```

`--field-size 8` fails the same way and the page renders empty (`drawn 73, not yet drawn 7`). The project
defines only six `Grid*` rows; a seventh needs the authored layout changed — disc data. Per the stop rule the
sheet is reported, not faked, and `quick_race.entries` is left at the official six.

## 4. Evidence

Run: `arcade TopRoot --pre-race --race-course tsukuba --race-car ka_01 --no-config --window 960x720`.

- Phantoms on (6 officials + 6 phantoms): `/mnt/ssd/studio/r9-evidence-fs12.png`,
  crop `/mnt/ssd/studio/r9-crop-fs12-left.png` — header `Field: 12 cars - 6 extra`; rows 7..12 with name and
  colour chip (Mazda white, LIFE grey, Fiat red, ...). Field 8 + 2: `/mnt/ssd/studio/r9-evidence-fs8.png`,
  crop `/mnt/ssd/studio/r9-crop-fs8-top.png` — `Field: 8 cars - 2 extra`, rows 7 and 8.
- Phantoms off: `/mnt/ssd/studio/r9-final-fs6-d3.png` — no panel; the authored sheet is the disc's six rows.
- Build: `nice -n 10 cmake --build build-linux --target MoonEngine -j4` → links clean.

## 5. What was not verified

- The phantoms-off frame is **not proven byte-identical by file hash**: the pre-grid camera is time-driven, so
  two runs of the same binary differ (as `a243732` already recorded). The phantoms-off guarantee rests on the
  `phantom_count <= 0` early return before any draw (`race_game_pregrid.inc:279`) and the unchanged
  `quick_race` six-row data, plus the crop above.
- The same authored-row limit was measured on `quick-arcade`; the other quick projects (freerun/practice/mt)
  were not re-measured, but they share the start-screen overlay and the same six-row quick work.
- Colour chips cover the normal field (≤8 extras, 2 columns). A very large lab field (>8 extras) drops to four
  compact text columns without chips to stay on screen.
