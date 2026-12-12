# Bad Apple egg — hint + hold-to-leave (2026-12-11 01:30)

## Done
- `src/platform/sdl/badapple.h/.c`: `badapple_set_hint_hook(fn,user)`; the egg play loop tracks key/pad/mouse input, computes a 3 s hint window, calls the hook each frame, and exits on a 1.2 s hold (logs `badapple: hint shown/hidden`, `badapple: hold leave`).
- `src/app/music_library_ui.inc`: `mlj_badapple_hint()` draws `HOLD ANY BUTTON TO LEAVE` with `ui_draw_string` using the page's own ui_project; hook installed around `badapple_easter_play()` in `mlj_badapple_tick()`.
- Windows cross-build: `/mnt/ssd/moonengine-ready/MoonEngine.exe` (19,598,231 B, contains the hint string).

## NOT verified (be honest with the captain)
- **The hint text does not appear in any screenshot yet.** Two captures of a live egg run
  (`/tmp/eggrun.MLj9eU/egg-hint-final.png`, `/mnt/ssd/studio/moon-badapple-hint.png`) show the wall
  with no text, while the log proves the state machine fired. Suspect: the wall's 3D geometry is
  depth-tested over the 2D glyph quads (or the font atlas is not bound during the wall), so the text
  is drawn and then hidden.
- Hold-to-leave (1.2 s) is proven only as a state machine (log line), not by watching the return to
  the jukebox on screen.

## Next step to fix
Draw the hint after disabling depth test / with the 2D layer forced on top of the wall
(candidate: `glDisable(GL_DEPTH_TEST)` around the hint draw, or draw the hint through
`plat_draw_glyph` in a pass after `video_flush2d()`), then re-run the egg and diff the bottom strip.
