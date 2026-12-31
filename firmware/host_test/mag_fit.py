#!/usr/bin/env python3
"""Fit a magnetometer calibration offline from a mag_record.py archive.

Two models:
  * full 3-D ellipsoid fit  -> offset + 3x3 soft-iron / axis-misalignment matrix
    (needs coverage on all three axes, e.g. the 60 s all-attitude rotation);
  * legacy min/max diagonal -> offset + per-axis scale, and the fallback when
    the archive is nearly planar (a yaw-only turntable sweep cannot determine
    the z cross-terms; fit them there and the result is a random z scale).

The firmware applies c = M * (raw - offset), gated on |c| staying near FIELD.
mag_fit.py prints the ready-to-paste 'CAL LOAD ...' line and optionally applies
it (--apply IP), which stores it in the device NVS, so one rotation is reusable.
"""
import argparse
import csv
import math
import sys
import urllib.parse
import urllib.request


def load(path):
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            try:
                rows.append([float(r["x_uT"]), float(r["y_uT"]), float(r["z_uT"])])
            except (KeyError, ValueError):
                pass
    return rows


def _solve_lstsq(rows, y):
    """min ||A x - y|| via numpy when available, else a small normal-equation
    Gaussian elimination so the script still works on a bare Python install."""
    try:
        import numpy as np
        A = np.asarray(rows, dtype=float)
        b = np.asarray(y, dtype=float)
        x, *_ = np.linalg.lstsq(A, b, rcond=None)
        return [float(v) for v in x]
    except ImportError:
        n = len(rows[0])
        AtA = [[0.0] * n for _ in range(n)]
        Atb = [0.0] * n
        for r, yi in zip(rows, y):
            for i in range(n):
                Atb[i] += r[i] * yi
                for j in range(n):
                    AtA[i][j] += r[i] * r[j]
        # Gauss-Jordan with partial pivoting
        for col in range(n):
            piv = max(range(col, n), key=lambda k: abs(AtA[k][col]))
            if abs(AtA[piv][col]) < 1e-18:
                raise ValueError("singular normal equations")
            AtA[col], AtA[piv] = AtA[piv], AtA[col]
            Atb[col], Atb[piv] = Atb[piv], Atb[col]
            d = AtA[col][col]
            for j in range(col, n):
                AtA[col][j] /= d
            Atb[col] /= d
            for r in range(n):
                if r == col:
                    continue
                f = AtA[r][col]
                if f:
                    for j in range(col, n):
                        AtA[r][j] -= f * AtA[col][j]
                    Atb[r] -= f * Atb[col]
        return Atb


def _sym_eig3(a):
    """Jacobi eigen-decomposition of a 3x3 symmetric matrix -> (values, vectors
    columns). Avoids requiring numpy in the fit path."""
    a = [row[:] for row in a]
    v = [[1.0 if i == j else 0.0 for j in range(3)] for i in range(3)]
    for _ in range(64):
        p, q = 0, 1
        best = 0.0
        for i in range(3):
            for j in range(i + 1, 3):
                if abs(a[i][j]) > best:
                    best = abs(a[i][j]); p, q = i, j
        if best < 1e-15:
            break
        app, aqq, apq = a[p][p], a[q][q], a[p][q]
        if abs(apq) < 1e-30:
            break
        phi = 0.5 * math.atan2(2.0 * apq, aqq - app)
        c, s = math.cos(phi), math.sin(phi)
        for k in range(3):
            akp, akq = a[k][p], a[k][q]
            a[k][p] = c * akp - s * akq
            a[k][q] = s * akp + c * akq
        for k in range(3):
            apk, aqk = a[p][k], a[q][k]
            a[p][k] = c * apk - s * aqk
            a[q][k] = s * apk + c * aqk
        for k in range(3):
            vkp, vkq = v[k][p], v[k][q]
            v[k][p] = c * vkp - s * vkq
            v[k][q] = s * vkp + c * vkq
    return [a[i][i] for i in range(3)], v


def _mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)]
            for i in range(3)]


def fit_ellipsoid(rows):
    """Algebraic ellipsoid fit. Returns dict with offset, mat (3x3), field,
    cond, rms_norm, or raises ValueError if not a usable ellipsoid."""
    n = len(rows)
    mean = [sum(r[i] for r in rows) / n for i in range(3)]
    # Center for conditioning; the fitted center is mapped back at the end.
    design = []
    for r in rows:
        x, y, z = (r[i] - mean[i] for i in range(3))
        design.append([x * x, y * y, z * z, 2 * x * y, 2 * x * z, 2 * y * z,
                       2 * x, 2 * y, 2 * z])
    p = _solve_lstsq(design, [1.0] * n)
    M = [[p[0], p[3], p[4]],
         [p[3], p[1], p[5]],
         [p[4], p[5], p[2]]]
    v = [p[6], p[7], p[8]]
    # Invert M (all we need is center = -M^-1 v and k = 1 + center_off^T M center_off)
    det = (M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) -
           M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
           M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]))
    if not math.isfinite(det) or abs(det) < 1e-18:
        raise ValueError("degenerate ellipsoid (singular quadratic form)")
    inv = [[0.0] * 3 for _ in range(3)]
    inv[0][0] = (M[1][1] * M[2][2] - M[1][2] * M[2][1]) / det
    inv[0][1] = (M[0][2] * M[2][1] - M[0][1] * M[2][2]) / det
    inv[0][2] = (M[0][1] * M[1][2] - M[0][2] * M[1][1]) / det
    inv[1][0] = inv[0][1]
    inv[1][1] = (M[0][0] * M[2][2] - M[0][2] * M[2][0]) / det
    inv[1][2] = (M[0][2] * M[1][0] - M[0][0] * M[1][2]) / det
    inv[2][0] = inv[0][2]
    inv[2][1] = inv[1][2]
    inv[2][2] = (M[0][0] * M[1][1] - M[0][1] * M[1][0]) / det
    u0 = [-sum(inv[i][j] * v[j] for j in range(3)) for i in range(3)]
    center = [mean[i] + u0[i] for i in range(3)]
    k = 1.0 + sum(u0[i] * (M[i][0] * u0[0] + M[i][1] * u0[1] + M[i][2] * u0[2])
                  for i in range(3))
    if not math.isfinite(k) or k <= 0.0:
        raise ValueError("ellipsoid equation has no positive radius")
    W = [[M[i][j] / k for j in range(3)] for i in range(3)]
    vals, vecs = _sym_eig3(W)
    if min(vals) <= 0.0:
        raise ValueError("fit is not an ellipsoid (non-positive curvature)")
    cond = max(vals) / min(vals)
    # Symmetric positive square root: A = R * sqrt(W). This preserves the sensor
    # axes (important: an arbitrary left orthogonal factor would rotate heading).
    s = [math.sqrt(v) for v in vals]
    A = [[sum(vecs[i][m] * s[m] * vecs[j][m] for m in range(3))
          for j in range(3)] for i in range(3)]
    semi = [1.0 / math.sqrt(v) for v in vals]
    field = sum(semi) / 3.0        # physical field scale (uT), axes averaged
    mat = [[field * A[i][j] for j in range(3)] for i in range(3)]
    norms = []
    for r in rows:
        d = [r[i] - center[i] for i in range(3)]
        c = [sum(mat[i][j] * d[j] for j in range(3)) for i in range(3)]
        norms.append(math.sqrt(sum(x * x for x in c)))
    m = sum(norms) / n
    rms = math.sqrt(sum((x - m) ** 2 for x in norms) / n)
    return {"offset": center, "mat": mat, "field": field, "cond": cond,
            "norm_rms": rms, "mat_diag": [mat[i][i] for i in range(3)]}


def legacy_fit(rows):
    lo = [min(r[i] for r in rows) for i in range(3)]
    hi = [max(r[i] for r in rows) for i in range(3)]
    span = [hi[i] - lo[i] for i in range(3)]
    off = [0.5 * (hi[i] + lo[i]) for i in range(3)]
    mean = sum(span) / 3.0
    sc = [mean / span[i] for i in range(3)]
    field = math.sqrt(sum(o * o for o in off))
    mat = [[0.0] * 3 for _ in range(3)]
    for i in range(3):
        mat[i][i] = sc[i]
    return {"offset": off, "mat": mat, "field": field, "span": span,
            "lo": lo, "hi": hi, "scale": sc}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csvfile")
    ap.add_argument("--apply", metavar="IP", help="send CAL LOAD to the device")
    a = ap.parse_args()

    rows = load(a.csvfile)
    if len(rows) < 100:
        print("only %d samples - record longer (--udp mode streams 10 Hz)" % len(rows))
        return 1

    lo = [min(r[i] for r in rows) for i in range(3)]
    hi = [max(r[i] for r in rows) for i in range(3)]
    span = [hi[i] - lo[i] for i in range(3)]
    print("samples : %d" % len(rows))
    for i, ax in enumerate("xyz"):
        v = "ok" if span[i] >= 20 else ("thin" if span[i] >= 1 else "FAIL(<1uT)")
        print("  axis %s: span %7.1f uT  min %8.2f  max %8.2f  %s"
              % (ax, span[i], lo[i], hi[i], v))
    bad = [i for i in range(3) if span[i] < 1.0]
    if bad:
        print("REJECT: axis/axes %s never swung - the archive itself lacks coverage; "
              "record a better rotation (all attitudes: roll/pitch/yaw) - do NOT force this in."
              % ",".join("xyz"[i] for i in bad))
        return 1

    use_full = min(span) >= 20.0
    fit = None
    if use_full:
        try:
            fit = fit_ellipsoid(rows)
            if fit["cond"] > 25.0:
                print("full 3-D fit is ill-conditioned (axis ratio %.1f) - "
                      "falling back to legacy diagonal calibration" % fit["cond"])
                fit = None
            elif any(abs(fit["mat"][i][j]) > 5.0 for i in range(3) for j in range(3)):
                print("full 3-D fit produced out-of-range matrix - falling back")
                fit = None
        except Exception as e:
            print("full 3-D ellipsoid fit failed (%s) - falling back" % e)
            fit = None
    else:
        thin = [ax for i, ax in enumerate("xyz") if span[i] < 20.0]
        print("NOTE: axis/axes %s span < 20 uT: a yaw-only sweep cannot determine "
              "the full 3-D soft-iron matrix. Use the legacy diagonal result or "
              "rotate through all attitudes." % ",".join(thin))

    if fit is None:
        fit = legacy_fit(rows)
        off = fit["offset"]; sc = fit["scale"]; field = fit["field"]
        mat = fit["mat"]
        mode = "legacy diagonal"
        print("offset  : %.2f, %.2f, %.2f uT" % tuple(off))
        print("scale   : %.3f, %.3f, %.3f" % tuple(sc))
        print("field   : %.1f uT (sample centre; expect ~30-65 away from steel)" % field)
    else:
        off = fit["offset"]; mat = fit["mat"]; field = fit["field"]
        sc = fit["mat_diag"]
        mode = "3-D ellipsoid (full 3x3)"
        print("offset  : %.2f, %.2f, %.2f uT" % tuple(off))
        print("scale(d): %.3f, %.3f, %.3f (diagonal of MAT)" % tuple(sc))
        print("MAT     : %.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f"
              % tuple(mat[i][j] for i in range(3) for j in range(3)))
        print("field   : %.1f uT  cond=%.1f  residual norm RMS=%.3f uT"
              % (field, fit["cond"], fit["norm_rms"]))
    print("model   : %s" % mode)

    off_s = "%.3f,%.3f,%.3f" % tuple(off)
    sc_s = "%.4f,%.4f,%.4f" % tuple(sc)
    mat_s = ",".join("%.5f" % mat[i][j] for i in range(3) for j in range(3))
    if fit is not None and mode.startswith("3-D"):
        cmd = "CAL LOAD OFF=%s SC=%s FIELD=%.1f MAT=%s" % (off_s, sc_s, field, mat_s)
    else:
        cmd = "CAL LOAD OFF=%s SC=%s FIELD=%.1f" % (off_s, sc_s, field)
    print("\npaste into any command console (web box / serial / udp_tool):")
    print("  " + cmd)

    if a.apply:
        url = "http://%s/cmd?c=%s" % (a.apply, urllib.parse.quote(cmd))
        with urllib.request.urlopen(url, timeout=5) as r:
            print("device says: %s" % r.read().decode("ascii", "replace").strip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
