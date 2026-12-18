"""Compares pc_<frame>.png with dc_<frame>.ppm (tools/compare_frames.sh)."""
import sys
from PIL import Image, ImageChops, ImageStat

W, H = 640, 480
COLS, ROWS = 4, 3


def main():
    shots, missing = sys.argv[1], 0
    for frame in sys.argv[2:]:
        n = f"{int(frame):04d}"
        try:
            pc = Image.open(f"{shots}/pc_{n}.png").convert("RGB").resize((W, H))
            dc = Image.open(f"{shots}/dc_{n}.ppm").convert("RGB").resize((W, H))
        except OSError as e:
            print(f"frame {frame}: {e}")
            missing = 1
            continue
        diff = ImageChops.difference(pc, dc)
        out = Image.new("RGB", (W * 3, H))
        for i, im in enumerate((pc, dc, diff)):
            out.paste(im, (W * i, 0))
        out.save(f"{shots}/cmp_{n}.png")
        mean = sum(ImageStat.Stat(diff).mean) / 3
        print(f"frame {frame}: mean difference {mean:.1f}/255; brightness PC > Dreamcast by area:")
        for r in range(ROWS):
            cells = []
            for c in range(COLS):
                box = (W * c // COLS, H * r // ROWS, W * (c + 1) // COLS, H * (r + 1) // ROWS)
                a, b = (ImageStat.Stat(im.convert("L").crop(box)).mean[0] for im in (pc, dc))
                cells.append(f"{a:3.0f} > {b:3.0f}")
            print("   " + " | ".join(cells))
    return missing


sys.exit(main())
