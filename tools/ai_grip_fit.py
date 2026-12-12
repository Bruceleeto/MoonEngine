#!/usr/bin/env python3
"""Fit the car's real grip to the AI's own corner speeds (Experiment 2c).

Input: the dumped racing line (--line) and a lab log with `watch:` lines that
carry `v=` (m/s) and `d=` (metres along the course). For every sample we know
the radius there from the line, so mu_implied = v^2 / (g * R). Near the apex of
each corner the AI should be at its grip limit; if the implied mu comes out well
under the 1.29 the game reports, the AI is NOT at the limit and that difference
is the time we can win.
"""
import argparse
import math
import re
import statistics

G = 9.81


def curvature(pts, i, span):
    n = len(pts)
    a, b, c = pts[(i - span) % n], pts[i % n], pts[(i + span) % n]
    ab, bc, ca = math.dist(a, b), math.dist(b, c), math.dist(c, a)
    if min(ab, bc, ca) < 1e-6:
        return 0.0
    cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    den = ab * bc * ca
    return 2.0 * cross / den if abs(den) > 1e-12 else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--line", required=True)
    ap.add_argument("--log", required=True)
    ap.add_argument("--car", type=int, default=1)
    ap.add_argument("--span", type=int, default=4)
    ap.add_argument("--grip", type=float, default=1.29)
    ap.add_argument("--vunit", choices=("kmh", "ms"), default="kmh",
                    help="unit of v= in the log (the watch trace prints km/h)")
    a = ap.parse_args()

    pts = [tuple(map(float, l.split(",")[:2])) for l in open(a.line) if l.strip()]
    n = len(pts)
    # metres per point (the dump samples the interpolator evenly)
    step = sum(math.dist(pts[i], pts[(i + 1) % n]) for i in range(n)) / n
    R = []
    for i in range(n):
        k = abs(curvature(pts, i, a.span))
        R.append(1e6 if k < 1e-6 else 1.0 / k)

    samples = []
    pat = re.compile(r"watch:.*car=(\d+).*v=([\d.]+).*d=([\d.]+)")
    for line in open(a.log, errors="ignore"):
        m = pat.search(line)
        if not m or int(m.group(1)) != a.car:
            continue
        v, d = float(m.group(2)), float(m.group(3))
        if a.vunit == "kmh":
            v /= 3.6
        samples.append((d, v))
    if not samples:
        raise SystemExit("no watch samples for car %d" % a.car)

    # bin by distance so each 10 m of track has one median speed
    bins = {}
    for d, v in samples:
        bins.setdefault(int(d // 10), []).append(v)
    track = []
    for b, vs in bins.items():
        i = int((b * 10) / step) % n
        track.append((b * 10, statistics.median(vs), R[i]))
    track.sort()

    # apexes: the local minima of speed, where the grip limit should bind
    apex = []
    for i in range(1, len(track) - 1):
        if track[i][1] <= track[i - 1][1] and track[i][1] <= track[i + 1][1]:
            apex.append(track[i])

    print("line: %d points, %.2f m/point, %.0f m lap" % (n, step, n * step))
    print("watch samples: %d   bins: %d   apexes: %d" % (len(samples), len(track), len(apex)))
    print()
    print("  d(m)   v(m/s)  R(m)   mu implied   v_limit")
    for d, v, r in apex:
        if r > 400:            # a "minimum" on a straight is traffic, not a limit
            continue
        mu = v * v / (G * r)
        vlim = math.sqrt(a.grip * G * r)
        print("%7.0f %7.1f %6.0f %10.2f %9.1f" % (d, v, r, mu, vlim))

    mus = [v * v / (G * r) for _, v, r in apex if 40 < r < 400]
    if mus:
        mus.sort()
        print()
        print("mu implied at apexes: median %.2f  p10 %.2f  p90 %.2f  (game says %.2f)"
              % (statistics.median(mus), mus[len(mus) // 10], mus[-max(1, len(mus) // 10)], a.grip))
        print("=> the AI is using %d%% of the grip it is given at the apex"
              % round(100 * statistics.median(mus) / a.grip))


if __name__ == "__main__":
    main()
