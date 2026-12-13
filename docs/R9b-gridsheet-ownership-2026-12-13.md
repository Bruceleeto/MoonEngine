# R9b — the grid sheet is the disc's own page, so the row extension stops

R9b ordered rows 7..N added to the "authored quick projects" that carry the pre-race grid
(`quick-arcade`, and `quick-freerun` / `quick-practice` / `quick-mt` if they share it), on the premise
(`docs/DISH-2026-12-13h.md`) that the sheet is **ours, not disc data**. That premise is false.

The recipe's own stop rule says: *"Do not touch the disc's own page data or the vanilla projects the game
ships. If a project is not ours, STOP and name it."* The sheet is on the retail disc. Named and stopped.

## What was measured

Disc: `/mnt/ssd/gt4/Gran Turismo 4 (USA) (v2.00).iso`
- `python3 tools/verify_iso.py ...` → `OK: NTSC-U (SCUS-97328)` (retail, not a modded disc)
- `python3 tools/vol_file.py ... ls /projects/quick-arcade` →
  `comp 60546 quick-arcade.adc`, `comp 56601 quick-arcade.mproject` (both inside GT4.VOL)

The six rows are authored in the **disc's `quick-arcade.mproject`**, not in this repo:
- `strings quick-arcade.mproject | grep '"Grid'` → `Grid1 Grid2 Grid3 Grid4 Grid5 Grid6` (no Grid7)
- The disc's `quick-arcade.adc` builds each row name dynamically (`ArcadeRoot['Grid' + (i+1)]`, disasm
  `L101`), then hides rows `numberOfEntries+1 .. 6` (`L132`). The row count is therefore the number of
  `Grid*` widgets the mproject declares — six.
- Hence a seventh entry fails as R9 already recorded:
  `undefined 'Grid7' in ArcadeRoot`.

The other pages are the same story, each a separate disc project:
- `quick-practice.mproject` → `Grid1..Grid6`
- `quick-freerun.mproject` → `Grid1` only
- `quick-mt.mproject` → `Grid1` only

No `quick-arcade` / `quick-freerun` / `quick-practice` / `quick-mt` project source exists in the tree, and
there is no `.adc`/`.mproject` authoring tool in `tools/` (only `tools/adhoc_dis.py`, a reader). A
`MOON_OVERLAY` is unset and `~/.local/share/MoonEngine/mods.ini` is empty, so nothing shadows the disc page.

## Result

- Rows 7..N: **not added.** Adding them means editing `/projects/quick-arcade/quick-arcade.mproject` (and the
  other quick projects) — the disc's vanilla page data. Forbidden by the stop rule.
- Gate 3 (six-car sheet pixel-identical after the change): **not run** — there is no change to make. The
  current six-car sheet is untouched.
- Gate 4 (12 rows interleaved on the sheet): **cannot be produced** from this sheet; it holds six. R9's
  native start-screen panel already lists the extra places, but that is a different surface than this page.
- Fit at 12 / 32 rows: **moot for this page** — it cannot reach 12 rows without the disc edit.

The only way to carry the row limit past six without touching disc data is the native overlay R9 already
built (the start-screen field panel), not the authored sheet.

## What was not verified

- Nothing in `src/` or the build was changed, so no `MoonEngine` rebuild was run for this recipe.
- Extracted disc copies used for the measurements live outside the repo at
  `/mnt/ssd/tmp/opencode/r9b/` (`quick-arcade.adc`, `quick-arcade.mproject`, `ArcadeRoot.gpb`, the other
  quick mprojects); none were committed.
