#!/usr/bin/env python3
"""Measure the strike bolt in an app screenshot: width in pixels, brightness, reach.

Usage: python3 tools/bolt_measure.py <png> [--bottom 45]

The bolt is the only large, near-white, desaturated structure in the sky band.
The HUD's own white text is small: it never spans 40+ rows in one column, so the
row-count test below separates the bolt from the HUD without knowing the HUD layout.

Prints: CORE_PX (widest horizontal run at any row of the bolt), HALO_PX (widest run
including the soft edge), ROWS (how many rows the bolt covers), TOP_LUM (brightest
row mean), VERDICT.
"""
import sys
from PIL import Image
import numpy as np

path = sys.argv[1]
band = 0.45
im = Image.open(path).convert("RGB")
a = np.asarray(im).astype(np.int16)
h, w, _ = a.shape
sky = a[: int(h * band)]
lum = sky.mean(axis=2)
mx = sky.max(axis=2)
mn = sky.min(axis=2)
core = (lum >= 245) & ((mx - mn) <= 22)
halo = (lum >= 205) & ((mx - mn) <= 55)

def columns_spanning(mask, min_rows):
    counts = mask.sum(axis=0)
    return np.nonzero(counts >= min_rows)[0]

cols = columns_spanning(core, 40)
if cols.size == 0:
    cols = columns_spanning(halo, 40)
    mask = halo
    kind = "halo-only"
else:
    mask = core
    kind = "core"

if cols.size == 0:
    print("BOLT NOT FOUND in the sky band (no column spans 40 rows)")
    sys.exit(2)

x0, x1 = int(cols.min()), int(cols.max())
sub_core = core[:, x0 : x1 + 1]
sub_halo = halo[:, x0 : x1 + 1]
rows = np.nonzero(sub_core.any(axis=1) | sub_halo.any(axis=1))[0]
y0, y1 = int(rows.min()), int(rows.max())

def widest_run(m):
    best = 0
    for r in m:
        run = 0
        for v in r:
            run = run + 1 if v else 0
            if run > best:
                best = run
    return best

core_px = widest_run(sub_core)
halo_px = widest_run(sub_halo)
row_lums = lum[y0 : y1 + 1, x0 : x1 + 1].max(axis=1)
print(f"bbox x {x0}..{x1}  y {y0}..{y1}  ({x1 - x0 + 1} x {y1 - y0 + 1})  found={kind}")
print(f"ROWS={y1 - y0 + 1}  CORE_PX={core_px}  HALO_PX={halo_px}  TOP_LUM={row_lums.max():.0f}")
ok = core_px >= 6 and halo_px >= 20 and (y1 - y0 + 1) >= 90 and row_lums.max() >= 250
print("VERDICT:", "PASS" if ok else "FAIL (need CORE_PX>=6, HALO_PX>=20, ROWS>=90, TOP_LUM>=250)")
sys.exit(0 if ok else 1)
