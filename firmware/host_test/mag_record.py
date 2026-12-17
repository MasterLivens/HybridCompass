#!/usr/bin/env python3
"""Archive raw $HCMAG magnetometer samples to a LOCAL file (magcal/).

One 60 s rotation is a physical chore; this makes it a one-time event: every
raw sample the device sees lands in a CSV under magcal/, and mag_fit.py can
re-derive the ellipsoid from that archive forever after - no second rotation.

Two ways to get the samples (both talk to the device over the network):

  # A) streaming (best): CAL REC ON on the device, telemetry destination set
  python host_test/mag_record.py --udp <IP> [--port 18100]

  # B) polling (zero config): pulls MAGSNAP over HTTP ~10 Hz
  python host_test/mag_record.py --http http://<IP>/

Start/stop recording on the device with 'CAL REC ON' / 'CAL REC OFF'
(mode A). Ctrl-C closes the file and prints the per-axis coverage spans.
"""
import argparse
import csv
import datetime
import json
import os
import socket
import sys
import time
import urllib.request

OUTDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "magcal")


def nmealike_parse(line):
    """$HCMAG,seq,up_ms,x,y,z*CS -> tuple or None (checksum verified)."""
    line = line.strip()
    if not line.startswith("$HCMAG,") or "*" not in line:
        return None
    body, cs = line[1:].split("*", 1)
    calc = 0
    for ch in body:
        calc ^= ord(ch)
    try:
        if calc != int(cs[:2], 16):
            return None
    except ValueError:
        return None
    f = body.split(",")
    if len(f) != 6:
        return None
    return int(f[1]), int(f[2]), *[float(v) for v in f[3:6]]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--udp", metavar="BIND_IP", help="listen mode: bind UDP")
    ap.add_argument("--port", type=int, default=18100)
    ap.add_argument("--http", metavar="URL", help="poll mode: e.g. http://10.11.71.104/")
    ap.add_argument("--hz", type=float, default=10.0, help="poll rate for --http")
    a = ap.parse_args()

    os.makedirs(OUTDIR, exist_ok=True)
    name = os.path.join(OUTDIR, "mag_%s.csv" % datetime.datetime.now().strftime("%Y%m%d_%H%M%S"))
    fout = open(name, "w", newline="")
    wr = csv.writer(fout)
    wr.writerow(["rx_epoch_s", "seq", "uptime_ms", "x_uT", "y_uT", "z_uT"])

    n = 0
    ext = [1e9, 1e9, 1e9]
    ekn = [-1e9, -1e9, -1e9]

    def emit(rec):
        nonlocal n
        wr.writerow([round(time.time(), 3), *rec])
        fout.flush()
        n += 1
        for i in range(3):
            ext[i] = min(ext[i], rec[2 + i])
            ekn[i] = max(ekn[i], rec[2 + i])
        if n % 100 == 0:
            sp = ", ".join("%.0f" % (ekn[i] - ext[i]) for i in range(3))
            print("%5d samples, span=(%s) uT" % (n, sp))

    print("writing %s (Ctrl-C to stop)" % name)
    try:
        if a.udp:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind((a.udp, a.port))
            print("listening udp %s:%d - arm the device with 'CAL REC ON'" % (a.udp, a.port))
            while True:
                data, _ = s.recvfrom(2048)
                for line in data.decode("ascii", "replace").split("\r\n"):
                    r = nmealike_parse(line)
                    if r:
                        emit(r)
        else:
            cmd = a.http.rstrip("/") + "/cmd?c=MAGSNAP"
            period = 1.0 / a.hz
            while True:
                t0 = time.time()
                try:
                    with urllib.request.urlopen(cmd, timeout=3) as r:
                        for line in r.read().decode("ascii", "replace").splitlines():
                            rec = nmealike_parse(line)
                            if rec:
                                emit(rec)
                except Exception as e:
                    print("poll dropped: %s" % e)
                dt = period - (time.time() - t0)
                if dt > 0:
                    time.sleep(dt)
    except KeyboardInterrupt:
        pass
    fout.close()
    if n:
        sp = ", ".join("%.1f" % (ekn[i] - ext[i]) for i in range(3))
        print("%d samples -> %s | span=(%s) uT" % (n, name, sp))
        print("next: python host_test/mag_fit.py %s" % name)
    else:
        print("no samples captured - for --udp check TLM HOST points here and "
              "'CAL REC ON' is armed; for --http check the device IP")


if __name__ == "__main__":
    main()
