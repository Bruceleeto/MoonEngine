#!/usr/bin/env python3
"""Pack a video into the BAD APPLE frame format the engine's car wall plays.

The car wall is monochrome: one bit per car, 1 = lit (white car), 0 = dark car.
So a frame is just `cols*rows` bits, and a whole video is a few tens of kilobytes.

Pack format (little endian, `docs/BAD-APPLE-FORMAT.md`):

    offset 0   magic   "BAPP"            4 bytes
    offset 4   version u16 = 1           2
    offset 6   cols    u16               2
    offset 8   rows    u16               2
    offset 10  fps     u16               2
    offset 12  frames  u32               4
    offset 16  frames, each ceil(cols*rows/8) bytes, row-major, bit 0 = pixel 0

Usage
    badapple_pack.py video.mp4 out.bpack --cols 32 --rows 24 --fps 15
    badapple_pack.py --test out.bpack --cols 32 --rows 24      # checkerboard, no video
    badapple_pack.py video.mp4 out.bpack --preview 0           # ASCII frame 0 to stdout

Requires ffmpeg on PATH, numpy and Pillow. The video stays the user's own file: never
commit the source or the pack (same rule as game data).
"""

import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

MAGIC = b"BAPP"
VERSION = 1


def bits_per_frame(cols, rows):
    return (cols * rows + 7) // 8


def pack_header(cols, rows, fps, frames):
    return struct.pack("<4sHHHHI", MAGIC, VERSION, cols, rows, fps, frames)


def frame_to_bits(grey, cols, rows, threshold, dither):
    """grey: HxW float array 0..255, already scaled. Returns packed bytes."""
    if grey.shape != (rows, cols):
        raise ValueError(f"expected {rows}x{cols}, got {grey.shape[1]}x{grey.shape[0]}")
    lit = grey > threshold
    if dither:
        # ordered 4x4 Bayer: only meaningful near the threshold
        bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]], float)
        bayer = (bayer / 16.0 - 0.5) * 48.0
        tile = np.tile(bayer, (rows // 4 + 1, cols // 4 + 1))[:rows, :cols]
        lit = (grey + tile) > threshold
    return np.packbits(lit.astype(np.uint8).reshape(-1), bitorder="little").tobytes()


def read_video(path, cols, rows, fps=None, crop=None, start=0.0, duration=None):
    """Yield (index, grey HxW float array) using one ffmpeg process."""
    vf = f"scale={cols}:{rows}:flags=area"
    if crop:
        vf = f"crop={crop},{vf}"
    cmd = ["ffmpeg", "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path]
    if duration:
        cmd += ["-t", str(duration)]
    if fps:
        cmd += ["-r", str(fps)]
    cmd += ["-vf", vf, "-f", "rawvideo", "-pix_fmt", "gray", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    size = cols * rows
    index = 0
    while True:
        buf = proc.stdout.read(size)
        if len(buf) < size:
            break
        yield index, np.frombuffer(buf, np.uint8).reshape(rows, cols).astype(np.float32)
        index += 1
    err = proc.stderr.read().decode("utf-8", "replace")
    proc.stdout.close()
    proc.wait()
    if proc.returncode != 0:
        raise RuntimeError(f"ffmpeg failed ({proc.returncode}): {err.strip()[:400]}")


def ascii_preview(bits, cols, rows):
    arr = np.unpackbits(np.frombuffer(bits, np.uint8), bitorder="little")[: cols * rows]
    arr = arr.reshape(rows, cols)
    return "\n".join("".join("#" if v else "." for v in row) for row in arr)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Pack a video into BAD APPLE car-wall frames")
    ap.add_argument("video", nargs="?", help="source video (your own file)")
    ap.add_argument("out", help="output .bpack")
    ap.add_argument("--cols", type=int, default=32)
    ap.add_argument("--rows", type=int, default=24)
    ap.add_argument("--fps", type=int, default=15, help="frame rate to sample at")
    ap.add_argument("--threshold", type=float, default=128.0)
    ap.add_argument("--dither", action="store_true")
    ap.add_argument("--crop", help="ffmpeg crop expression, e.g. 1440:1080:240:0")
    ap.add_argument("--start", type=float, default=0.0)
    ap.add_argument("--duration", type=float)
    ap.add_argument("--test", action="store_true", help="write a checkerboard pack, no video")
    ap.add_argument("--preview", type=int, help="print this frame as ASCII and exit")
    args = ap.parse_args(argv)

    if args.cols * args.rows > 65535:
        sys.exit("cols*rows is too large for one frame's bit pack")

    if args.test:
        frames = 60
        out = bytearray(pack_header(args.cols, args.rows, args.fps, frames))
        for f in range(frames):
            img = np.fromfunction(lambda y, x: ((x + y + f) % 2) * 255.0, (args.rows, args.cols))
            out += frame_to_bits(img.astype(np.float32), args.cols, args.rows, args.threshold, False)
        with open(args.out, "wb") as fh:
            fh.write(out)
        print(json.dumps({"out": args.out, "cols": args.cols, "rows": args.rows,
                          "fps": args.fps, "frames": frames, "bytes": len(out)}))
        return

    if not args.video:
        sys.exit("a video file is required unless --test is given")

    if args.preview is not None:
        for i, grey in read_video(args.video, args.cols, args.rows, args.fps, args.crop,
                                  args.start, args.duration):
            if i == args.preview:
                bits = frame_to_bits(grey, args.cols, args.rows, args.threshold, args.dither)
                print(ascii_preview(bits, args.cols, args.rows))
                return
        sys.exit(f"frame {args.preview} not reached")

    frames = []
    for _i, grey in read_video(args.video, args.cols, args.rows, args.fps, args.crop,
                               args.start, args.duration):
        frames.append(frame_to_bits(grey, args.cols, args.rows, args.threshold, args.dither))

    with open(args.out, "wb") as fh:
        fh.write(pack_header(args.cols, args.rows, args.fps, len(frames)))
        for f in frames:
            fh.write(f)
    print(json.dumps({"out": args.out, "cols": args.cols, "rows": args.rows, "fps": args.fps,
                      "frames": len(frames), "bytes": os.path.getsize(args.out)}))


if __name__ == "__main__":
    main()
