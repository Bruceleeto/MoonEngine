#!/usr/bin/env python3
"""Check a BAD APPLE car-wall screenshot against the grid it should show.

Counts cars, then samples the brightness of every expected cell and compares it with the
test pattern. Cell sampling (not blob counting) is what makes this reliable: on an all-lit
run neighbouring cars touch and merge into one blob, which makes a blob count lie.

Usage
    badapple_count.py shot.png --cols 16 --rows 12 [--pattern checker|allon|alloff]

Exit 0 = PASS, 1 = FAIL, 2 = cannot read the image.
"""
import argparse
import sys

import numpy as np
from PIL import Image


def cell_means(im, cols, rows, threshold):
    """Bounding box of everything lit, then the mean brightness of each grid cell."""
    mask = im > threshold
    if not mask.any():
        return None, None, 0
    ys, xs = np.where(mask)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    box = im[y0:y1, x0:x1]
    h, w = box.shape
    means = np.zeros((rows, cols))
    for r in range(rows):
        for c in range(cols):
            cell = box[r * h // rows:(r + 1) * h // rows, c * w // cols:(c + 1) * w // cols]
            # the brightest 20% of the cell is the car; averages would drown in the ground
            if cell.size:
                means[r, c] = np.percentile(cell, 90)
    return means, (x1 - x0, y1 - y0), int(mask.sum())


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("shot")
    ap.add_argument("--cols", type=int, required=True)
    ap.add_argument("--rows", type=int, required=True)
    ap.add_argument("--pattern", default="", choices=["", "checker", "allon", "alloff"])
    ap.add_argument("--threshold", type=float, default=40.0)
    ap.add_argument("--settle", type=float, default=0.85, help="fraction of cells that must agree")
    args = ap.parse_args(argv)

    try:
        im = np.asarray(Image.open(args.shot).convert("L"), dtype=float)
    except Exception as exc:  # pragma: no cover
        sys.stderr.write(f"cannot read {args.shot}: {exc}\n")
        return 2

    means, extent, lit = cell_means(im, args.cols, args.rows, args.threshold)
    ok = True
    if means is None:
        if args.pattern == "alloff":
            print(f"alloff: nothing lit (image mean {im.mean():.2f})")
            print("RESULT PASS")
            return 0
        print(f"FAIL nothing lit at all (image mean {im.mean():.2f})")
        return 1

    print(f"grid={args.cols}x{args.rows} extent={extent} lit_px={lit} "
          f"cell_min={means.min():.1f} cell_max={means.max():.1f}")

    if args.pattern in ("allon", "alloff"):
        bright = means > args.threshold
        want = args.pattern == "allon"
        agree = float((bright == want).mean())
        print(f"cells agreeing with {args.pattern}: {agree:.0%}")
        if agree < 0.95:
            print(f"FAIL {agree:.0%} of cells are {args.pattern}, wanted 95%")
            ok = False
        empties = int((~bright).sum()) if want else int(bright.sum())
        if empties:
            print(f"note: {empties} cell(s) disagree")
    elif args.pattern == "checker":
        bright = means > args.threshold
        xy = np.indices(bright.shape).sum(axis=0) % 2 == 0
        agree_00 = float((bright == xy).mean())
        agree_01 = float((bright == ~xy).mean())
        agree = max(agree_00, agree_01)
        print(f"checker agreement: {agree:.0%} (parity 0: {agree_00:.0%}, parity 1: {agree_01:.0%})")
        if agree < args.settle:
            print(f"FAIL checker agreement {agree:.0%} < {args.settle:.0%}")
            ok = False
        # a cell that never lights or never darkens means the grid is misaligned
        if agree < 0.99:
            print("note: misalignment shows as rows/columns that disagree together "
                  f"(per-row: {[round(float(a),2) for a in (bright == xy).mean(axis=1)]})")

    print("RESULT PASS" if ok else "RESULT FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
