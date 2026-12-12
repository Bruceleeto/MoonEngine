# DISH — the cog next to the HP, take 3 (it must be a full cog)

MODE: BUILD. R2 fixed the number's position and broke the badge: the cog is squashed to a 2 px
sliver. Fix that and nothing else.

## R3 — full-size cog after the untouched text

### Measured at a5294d8 (Caine, 2026-12-09, real path, 1280x720)

| case | text x range | cog x range |
|---|---|---|
| no swap | 774-838 | none |
| swap 341 HP | 758-838 | **848-849 (a sliver)** |
| swap 18 HP | 781-838 | **848-849 (a sliver)** |

R2's text position is right: the power text ends at **838** in every case, exactly as vanilla. The
badge is wrong: 2 px wide instead of ~24, and it sits at the right edge of a limit that is far too
small.

**There is room.** The Driven column's own glyphs start at **x=1005** in the same row, so the empty
band from 838 to 1005 is 167 px wide. The cog belongs at **~842-866**.

### Why it collapsed

The clamp mixes coordinate spaces: `right_limit = f.x - w->x + driven->x` subtracts the widget's
own x from an absolute frame x. Compute the limit in the SAME space the text geometry is computed
in (the widget frame `f`), i.e. convert the Driven sibling's offset with
`(driven->x - w->x) * scale` and add `f.x`.

### The change

- Keep R2's text behaviour exactly (no reservation, no shift, vanilla geometry).
- Draw the badge at `text_right + 4`, full size (24 virtual px), scaled by `w->scale_x/scale_y`.
- Clamp against the Driven column's left edge minus a 4 px margin — never against the power cell's
  own width, and never against the clip rect unless the clip is genuinely smaller.
- If the remaining space is under 16 px, do NOT draw a sliver: shrink no further than 16 px, and if
  even that does not fit, skip the badge and say so in the report.

### Gates

1. Same route: `MoonEngine "<disc>" gtmode TopRoot --window 1280x720 --renderer opengl` under
   Xvfb, `Return` (Home), `Return` (Garage), capture 1280x720.
2. No `engine-swaps.ini` → pixel-identical to `/tmp/r2-noswap.png`. Report the changed count (0).
3. `slot 1 35b r34_skyline_gtr_m_nur_02` (341 HP) and `slot 1 1b fiat_500f_65` (18 HP): report text
   right edge, cog x range and cog width for each. Cog width must be **>= 20 px** in both, and the
   text's right edge must stay 838.
4. `engine_swaps_tests` only.

### Do not break

The text position R2 established, R1's removal of the year-column badge, the race swap path, the
save format, vanilla drawing.
