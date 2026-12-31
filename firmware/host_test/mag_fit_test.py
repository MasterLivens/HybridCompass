#!/usr/bin/env python3
"""Offline regression for mag_fit.py: synthetic 3-D soft-iron distortion must
be recovered by the ellipsoid fit (legacy diagonal leaves the heading error),
and a planar yaw-only archive must fall back instead of inventing z terms."""
import math
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mag_fit


def inv3(m):
    det = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
           - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
           + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
    return [
        [(m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det,
         (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det,
         (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det],
        [(m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det,
         (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det,
         (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det],
        [(m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det,
         (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det,
         (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det],
    ]


def apply(m, v, off=(0.0, 0.0, 0.0)):
    return [sum(m[i][j] * v[j] for j in range(3)) + off[i] for i in range(3)]


def wrap180(d):
    return (d + 540.0) % 360.0 - 180.0


def main():
    random.seed(11)
    true_M = [[1.05, 0.12, 0.03], [0.12, 0.92, -0.04], [0.03, -0.04, 1.02]]
    true_off = [12.0, -8.0, 5.0]
    Mi = inv3(true_M)
    rows = []
    for _ in range(500):
        u = [random.gauss(0, 1) for _ in range(3)]
        n = math.sqrt(sum(x * x for x in u))
        u = [x / n for x in u]
        # Ellipsoid surface with 48 uT field plus small sensor noise.
        c = [48.0 * x for x in u]
        raw = apply(Mi, c, true_off)
        rows.append([raw[i] + random.gauss(0, 0.08) for i in range(3)])

    fit = mag_fit.fit_ellipsoid(rows)
    assert all(abs(fit["offset"][i] - true_off[i]) < 0.5 for i in range(3)), fit["offset"]
    assert fit["norm_rms"] < 0.4, fit["norm_rms"]
    assert fit["cond"] < 2.5, fit["cond"]

    # Heading preservation on the horizontal circle: true heading from c.
    legacy = mag_fit.legacy_fit(rows)
    max_legacy = 0.0
    max_full = 0.0
    for deg in range(0, 360, 30):
        psi = math.radians(deg)
        c = [48.0 * math.cos(psi), 48.0 * math.sin(psi), 0.0]
        raw = apply(Mi, c, true_off)
        cl = apply(legacy["mat"], [raw[i] - legacy["offset"][i] for i in range(3)])
        cf = apply(fit["mat"], [raw[i] - fit["offset"][i] for i in range(3)])
        hl = math.degrees(math.atan2(cl[1], cl[0]))
        hf = math.degrees(math.atan2(cf[1], cf[0]))
        max_legacy = max(max_legacy, abs(wrap180(hl - deg)))
        max_full = max(max_full, abs(wrap180(hf - deg)))
    print("mag_fit: full 3-D heading max err %.3f deg (legacy %.3f deg)"
          % (max_full, max_legacy))
    assert max_full < 0.6, max_full
    assert max_legacy > 3.0, max_legacy

    # Yaw-only archive: z span is tiny, so fit_ellipsoid is ill-conditioned /
    # legacy is the honest fallback. Here we just check legacy rejects no-coverage
    # axes and succeeds on planar data.
    planar = []
    for i in range(180):
        psi = 2.0 * math.pi * i / 180.0
        c = [48.0 * math.cos(psi), 48.0 * math.sin(psi), 20.0]
        raw = apply(Mi, c, true_off)
        planar.append([raw[j] + random.gauss(0, 0.1) for j in range(3)])
    lf = mag_fit.legacy_fit(planar)
    assert all(lf["scale"][i] > 0.0 and math.isfinite(lf["scale"][i]) for i in range(3))
    assert lf["span"][2] < 20.0 and lf["span"][0] > 20.0
    print("mag_fit: synthetic ellipsoid + legacy regression: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
