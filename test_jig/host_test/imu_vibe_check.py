#!/usr/bin/env python3
"""Capture compass IMU telemetry ($HCLPI over UDP) to check fixture vibration.

The compass device pushes $HCLPI (roll,pitch,gyro xyz,acc xyz,mag xyz) at the
configured TLM rate (20 Hz configured; actual ~11-12 Hz on the bench LAN).
Configure it once (over Web / HTTP, no serial):

  curl "http://<compass-ip>/cmd?c=TLM%20HOST%3D<pc-ip>%20PORT%3D18100%20RATE%3D20%20ON"

Usage (from PC on the same Windows/Linux machine):
  python test_jig/host_test/imu_vibe_check.py --seconds 10 --out static.csv
  python test_jig/host_test/imu_vibe_check.py --seconds 12 --move 30 --rpm 20 \
         --jig http://192.168.6.164 --out move.csv
"""
import argparse
import csv
import math
import socket
import time
import urllib.parse
import urllib.request


def jig_cmd(base, cmd):
    url = base.rstrip('/') + '/cmd?c=' + urllib.parse.quote(cmd)
    try:
        with urllib.request.urlopen(url, timeout=5) as r:
            return r.read().decode('utf-8', 'replace').strip()
    except Exception as e:
        return 'ERR ' + str(e)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--port', type=int, default=18100)
    ap.add_argument('--seconds', type=float, default=10.0)
    ap.add_argument('--jig', default='http://192.168.6.164')
    ap.add_argument('--move', type=float, default=0.0,
                    help='table degrees to jog after --delay (0 = static only)')
    ap.add_argument('--rpm', type=float, default=20.0)
    ap.add_argument('--delay', type=float, default=1.5)
    a = ap.parse_args()

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('0.0.0.0', a.port))
    s.settimeout(0.05)

    f = open(a.out, 'w', newline='')
    w = csv.writer(f)
    w.writerow(['t_s', 'roll_deg', 'pitch_deg', 'gx_dps', 'gy_dps', 'gz_dps',
                'ax_ms2', 'ay_ms2', 'az_ms2', 'mx_uT', 'my_uT', 'mz_uT',
                'acc_norm', 'gyro_norm', 'mag_norm', 'phase'])

    t0 = time.time()
    moved = False
    t_move = None
    rows = []
    while time.time() - t0 < a.seconds:
        el = time.time() - t0
        if a.move and not moved and el >= a.delay:
            print('CMD', jig_cmd(a.jig, 'MOTOR JOG %.2f SPD=%.1f ACC=50' % (a.move, a.rpm)))
            moved = True
            t_move = el
            moved_at = time.time() - t0
        try:
            data, _ = s.recvfrom(4096)
        except socket.timeout:
            continue
        now = time.time() - t0
        for ln in data.decode('ascii', 'replace').split('\r\n'):
            if not ln.startswith('$HCLPI,'):
                continue
            try:
                fld = [float(x) for x in ln[1:].split('*')[0].split(',')[1:12]]
            except ValueError:
                continue
            if len(fld) != 11:
                continue
            roll, pitch, gx, gy, gz, ax, ay, az, mx, my, mz = fld
            gxd, gyd, gzd = (gx * 180 / math.pi, gy * 180 / math.pi,
                             gz * 180 / math.pi)
            an = math.sqrt(ax * ax + ay * ay + az * az)
            gn = math.sqrt(gxd * gxd + gyd * gyd + gzd * gzd)
            mn = math.sqrt(mx * mx + my * my + mz * mz)
            phase = 'static'
            if a.move:
                phase = 'pre' if (t_move is None or now < t_move) else 'move'
            w.writerow([round(now, 3), roll, pitch, round(gxd, 4), round(gyd, 4),
                        round(gzd, 4), ax, ay, az, mx, my, mz,
                        round(an, 4), round(gn, 3), round(mn, 3), phase])
            rows.append((now, fld, phase))
    f.close()
    s.close()

    if a.move and moved:
        print('RET', jig_cmd(a.jig, 'MOTOR JOG %.2f SPD=%.1f ACC=50' % (-a.move, a.rpm)))

    print('saved %d samples -> %s (%.2f Hz)' %
          (len(rows), a.out, len(rows) / max(a.seconds, 1e-6)))
    if not rows:
        return
    def stats(vals):
        m = sum(vals) / len(vals)
        sd = math.sqrt(sum((v - m) ** 2 for v in vals) / len(vals))
        return m, sd, max(vals) - min(vals)
    names = ['roll', 'pitch', 'gx', 'gy', 'gz', 'ax', 'ay', 'az', 'mx', 'my', 'mz']
    for i, n in enumerate(names):
        v = [r[1][i] for r in rows]
        if n in ('gx', 'gy', 'gz'):
            v = [x * 180 / math.pi for x in v]
        m, sd, p2p = stats(v)
        print('%-6s mean %9.4f std %8.4f p2p %8.4f' % (n, m, sd, p2p))


if __name__ == '__main__':
    main()
