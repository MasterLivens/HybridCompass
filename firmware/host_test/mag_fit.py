#!/usr/bin/env python3
"""Fit a magnetometer calibration offline from a mag_record.py archive.

Same math as the firmware (min/max ellipsoid, hc_cfg.c hc_magcal_finish), so
the numbers mean the same thing. Prints a verdict per axis and either the
ready-to-paste 'CAL LOAD ...' command or applies it directly (--apply IP),
which stores it in the device NVS. This is what makes the single 60 s
rotation reusable: re-fit later from the archived file, no re-rotation.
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
    off = [0.5 * (hi[i] + lo[i]) for i in range(3)]
    mean = sum(span) / 3.0
    sc = [mean / span[i] for i in range(3)]
    field = math.sqrt(sum(o * o for o in off))

    print("samples : %d" % len(rows))
    for i, ax in enumerate("xyz"):
        v = "ok" if span[i] >= 20 else ("thin" if span[i] >= 1 else "FAIL(<1uT)")
        print("  axis %s: span %7.1f uT  min %8.2f  max %8.2f  %s"
              % (ax, span[i], lo[i], hi[i], v))
    print("offset  : %.2f, %.2f, %.2f uT" % tuple(off))
    print("scale   : %.3f, %.3f, %.3f" % tuple(sc))
    print("field   : %.1f uT (sample centre; expect ~30-65 away from steel)" % field)

    bad = [i for i in range(3) if span[i] < 1.0]
    if bad:
        print("REJECT: axis/axes %s never swung - the archive itself lacks coverage; "
              "record a better rotation (or a second file) - do NOT force this in."
              % ",".join("xyz"[i] for i in bad))
        return 1
    thin = [i for i in range(3) if span[i] < 20.0]
    if thin:
        print("WARN: thin axis/axes %s: fit will be noisy; consider more rotation "
              "around that axis before trusting this." % ",".join("xyz"[i] for i in thin))

    cmd = "CAL LOAD OFF=%.2f,%.2f,%.2f SC=%.3f,%.3f,%.3f FIELD=%.1f" % (
        *off, *sc, field)
    print("\npaste into any command console (web box / serial / udp_tool):")
    print("  " + cmd)

    if a.apply:
        url = "http://%s/cmd?c=%s" % (a.apply, urllib.parse.quote(cmd))
        with urllib.request.urlopen(url, timeout=5) as r:
            print("device says: %s" % r.read().decode("ascii", "replace").strip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
