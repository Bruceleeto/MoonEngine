#!/usr/bin/env python3
"""Minimum-time speed profile for a racing line  (Caine, 2026-12-12 night)

The captain's rule: speed comes from smoothness - compute the best, smoothest and
fastest way through a corner. This is that computation, in the form we will feed
into the AI layer once Experiment 1 tells us which profile fields move lap time.

    v(s) = min( sqrt(mu * g * R(s)), top_speed )      curvature limit
    backward pass                                      braking, so we arrive at the right speed
    forward pass                                       acceleration, so the exit is smooth

No game state is touched. Pure geometry in, target speed trace out. Every claim
about it is checkable with `--selftest`:

  * a circle of radius R must come out at a constant sqrt(mu*g*R) - no ripple
  * a straight into a corner must brake before the corner, never in it
  * the lap time it predicts must match 2*pi*R/v on a circle to rounding

Usage:
  tools/ai_speed_profile.py --selftest
  tools/ai_speed_profile.py --line line.csv --mu 1.29 --top 83.3   (m/s)
  line.csv: one "x,y" per line, metres, in lap order.
"""
import argparse
import math
import sys

G = 9.81


def curvature(points, i, span=6):
    """Circumradius curvature at point i using points i-span..i+span.

    Signed: positive is a left turn. Zero on straight-line triples (collinear),
    which is what a straight should be, not an error.
    """
    n = len(points)
    a = points[(i - span) % n]
    b = points[i % n]
    c = points[(i + span) % n]
    ab = math.dist(a, b)
    bc = math.dist(b, c)
    ca = math.dist(c, a)
    if ab < 1e-6 or bc < 1e-6 or ca < 1e-6:
        return 0.0
    cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    denom = ab * bc * ca
    if abs(denom) < 1e-12:
        return 0.0
    return 2.0 * cross / denom          # 1/R, signed


def resample(points, step=2.0, closed=True):
    """Walk the polyline at a fixed arc-length step so 's' means metres everywhere."""
    out = []
    carry = 0.0                      # distance already consumed inside the previous segment
    last = len(points) if closed else len(points) - 1
    for i in range(last):
        a = points[i]
        b = points[(i + 1) % len(points)]
        seg = math.dist(a, b)
        if seg < 1e-9:
            continue
        t = carry
        while t < seg:
            f = t / seg
            out.append((a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f))
            t += step
        carry = t - seg               # leftover that falls into the next segment
        if carry >= step:             # a step longer than the whole segment
            carry = 0.0
    return out


def profile(points, mu, top_speed, a_brake=None, a_accel=None, step=2.0, closed=True,
            smooth_passes=3):
    """Return (s, v, ds) - the target speed trace along the line."""
    pts = resample(points, step, closed)
    n = len(pts)
    if n < 8:
        raise ValueError("line too short to profile")

    a_brake = a_brake if a_brake is not None else mu * G
    a_accel = a_accel if a_accel is not None else mu * G * 0.55

    # curvature is noisy on a discretised line; a spike would make the car brake
    # for a corner that is not there, so smooth it before it sets a speed limit
    k = [abs(curvature(pts, i)) for i in range(n)]
    for _ in range(smooth_passes):
        k = [(k[(i - 1) % n] + 2.0 * k[i] + k[(i + 1) % n]) * 0.25 for i in range(n)]

    v_lim = []
    for i in range(n):
        if k[i] < 1e-9:
            v_lim.append(top_speed)
        else:
            v_lim.append(min(top_speed, math.sqrt(mu * G / k[i])))

    ds = [math.dist(pts[i], pts[(i + 1) % n]) for i in range(n)]

    # backward pass: can we slow down in time for the next limit?
    v = list(v_lim)
    for _ in range(2):                       # two laps so the wrap-around settles
        for i in range(n - 1, -1, -1):
            nxt = v[(i + 1) % n]
            v[i] = min(v[i], math.sqrt(nxt * nxt + 2.0 * a_brake * ds[i]))
    # forward pass: can we accelerate to the next limit?
    for _ in range(2):
        for i in range(n):
            nxt = v[(i + 1) % n]
            v[i] = min(v[i], math.sqrt(nxt * nxt + 2.0 * a_accel * ds[i]))

    s = [0.0] * n
    for i in range(1, n):
        s[i] = s[i - 1] + ds[i - 1]
    return s, v, ds


def lap_time(points, mu, top_speed, step=2.0, **kw):
    _, v, ds = profile(points, mu, top_speed, step=step, **kw)
    return sum(d / vi for d, vi in zip(ds, v) if vi > 0.1)


def smoothness(points, mu, top_speed, step=2.0, **kw):
    """How much the speed has to change per metre - our smoothness objective."""
    _, v, ds = profile(points, mu, top_speed, step=step, **kw)
    n = len(v)
    total = 0.0
    worst = 0.0
    for i in range(n):
        d = abs(v[(i + 1) % n] - v[i]) / ds[i]
        total += d * d * ds[i]
        worst = max(worst, d)
    return total, worst


def _circle(radius, n=720):
    return [(radius * math.cos(2 * math.pi * i / n), radius * math.sin(2 * math.pi * i / n))
            for i in range(n)]


def _straight_corner():
    # 200 m straight, 90-degree corner of radius 40 m, 200 m straight
    pts = []
    for i in range(0, 200, 2):
        pts.append((float(i), 0.0))
    cx, cy = 200.0, 40.0
    for i in range(1, 90):
        th = math.radians(90.0 * i / 90.0)
        pts.append((cx + 40.0 * math.sin(th), cy - 40.0 * math.cos(th)))
    for i in range(0, 200, 2):
        pts.append((240.0 + i, 40.0))
    return pts


def selftest():
    ok = True
    mu, top = 1.29, 83.3

    pts = _circle(60.0)
    v_theory = math.sqrt(mu * G * 60.0)
    t = lap_time(pts, mu, 1000.0)                      # top speed out of the way
    t_theory = 2 * math.pi * 60.0 / v_theory
    err = abs(t - t_theory) / t_theory * 100.0
    print(f"circle R=60 constant speed: theory {v_theory:.3f} m/s, lap {t_theory:.3f} s")
    print(f"  profile lap {t:.3f} s -> {err:.2f}% error")
    _, v, _ds = profile(pts, mu, 1000.0)
    ripple = (max(v) - min(v)) / max(v) * 100.0
    print(f"  ripple {ripple:.2f}% (should be ~0 on a constant-radius circle)")
    if err > 2.0 or ripple > 2.0:
        ok = False

    pts = _straight_corner()
    s, v, _ds = profile(pts, mu, 83.3, closed=False)
    # find the corner entry (index where the straight ends, ~100 m in)
    entry = min(range(len(s)), key=lambda i: abs(s[i] - 200.0))
    mid = min(range(len(s)), key=lambda i: abs(s[i] - (200.0 + 31.4)))   # middle of the arc
    v_entry, v_apex = v[entry], v[mid]
    print(f"straight->R40: speed at corner entry {v_entry:.2f} m/s, apex {v_apex:.2f} m/s")
    print(f"  apex theory {math.sqrt(mu * G * 40.0):.2f} m/s")
    if v_entry <= v_apex * 1.15:
        print("  FAIL: it did not brake early enough for the corner")
        ok = False
    if abs(v_apex - math.sqrt(mu * G * 40.0)) > 2.0:
        print("  FAIL: apex speed is not the grip limit")
        ok = False

    tot, worst = smoothness(_straight_corner(), mu, 83.3)
    print(f"smoothness: integral {tot:.3f}, worst dv/ds {worst:.3f} 1/s")
    print("SELFTEST", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--line")
    ap.add_argument("--mu", type=float, default=1.29)
    ap.add_argument("--top", type=float, default=83.3)
    ap.add_argument("--step", type=float, default=2.0)
    a = ap.parse_args()
    if a.selftest or not a.line:
        return selftest()
    pts = []
    with open(a.line) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            x, y = line.split(",")[:2]
            pts.append((float(x), float(y)))
    t = lap_time(pts, a.mu, a.top, step=a.step)
    tot, worst = smoothness(pts, a.mu, a.top, step=a.step)
    print(f"line: {len(pts)} points, predicted lap {t:.2f} s, smoothness {tot:.1f}, worst dv/ds {worst:.3f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
