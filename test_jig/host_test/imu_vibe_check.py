#!/usr/bin/env python3
"""Capture compass IMU telemetry ($HCLPI over UDP) and jig motor position.

Used to measure fixture ringing/vibration:
  - listens to $HCLPI (roll,pitch,gyro xyz,acc xyz,mag xyz) at the compass's
    configured TLM rate (20 Hz configured; LAN capture ~11-12 Hz on the bench)
  - polls the jig controller's /status.json in a background thread and records
    jig_pos_deg, jig_reached, jig_en
  - optional --move triggers `MOTOR JOG <deg> SPD=<rpm> ACC=50` after --delay
    and automatically segments rows into pre / move / post phases using the
    actual command time and the observed jig_reached transition
  - prints per-phase statistics, gyro peak/integrated angle and settling time

Configure the compass once (over Web/HTTP):
  curl "http://<compass-ip>/cmd?c=TLM%20HOST%3D<pc-ip>%20PORT%3D18100%20RATE%3D20%20ON"

Usage:
  python test_jig/host_test/imu_vibe_check.py --seconds 10 --out static.csv
  python test_jig/host_test/imu_vibe_check.py --seconds 12 --move 30 --rpm 20 \
         --jig http://192.168.6.164 --out move.csv
"""
import argparse
import csv
import json
import math
import socket
import threading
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


class JigPoller(threading.Thread):
    def __init__(self, base, period=0.15):
        super().__init__(daemon=True)
        self.base = base.rstrip('/')
        self.period = period
        self.stop_ev = threading.Event()
        self.lock = threading.Lock()
        self.pos = None
        self.reached = None
        self.en = None

    def run(self):
        while not self.stop_ev.is_set():
            try:
                with urllib.request.urlopen(self.base + '/status.json', timeout=1.5) as r:
                    d = json.load(r)
                with self.lock:
                    self.pos = d.get('m_pos')
                    self.reached = d.get('m_reached')
                    self.en = d.get('m_en')
            except Exception:
                pass
            self.stop_ev.wait(self.period)

    def snapshot(self):
        with self.lock:
            return self.pos, self.reached, self.en


def st(vals):
    if not vals:
        return float('nan'), float('nan'), float('nan')
    m = sum(vals) / len(vals)
    sd = math.sqrt(sum((v - m) ** 2 for v in vals) / len(vals))
    return m, sd, max(vals) - min(vals)


def phase_stats(rows, name):
    if not rows:
        print('--- %s: no samples' % name)
        return
    print('--- %s: n=%d' % (name, len(rows)))
    keys = [('roll_deg', 'roll'), ('pitch_deg', 'pitch'),
            ('gx_dps', 'gx'), ('gy_dps', 'gy'), ('gz_dps', 'gz'),
            ('ax_ms2', 'ax'), ('ay_ms2', 'ay'), ('az_ms2', 'az'),
            ('mx_uT', 'mx'), ('my_uT', 'my'), ('mz_uT', 'mz'),
            ('acc_norm', '|a|'), ('mag_norm', '|B|')]
    for k, label in keys:
        vals = [r[k] for r in rows]
        m, sd, p2p = st(vals)
        print('  %-6s mean %9.4f std %8.4f p2p %8.4f' % (label, m, sd, p2p))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--port', type=int, default=18100)
    ap.add_argument('--seconds', type=float, default=10.0)
    ap.add_argument('--jig', default='http://192.168.6.164')
    ap.add_argument('--compass', default='', help='compass IP (documentation only)')
    ap.add_argument('--move', type=float, default=0.0,
                    help='table degrees to jog after --delay (0 = static only)')
    ap.add_argument('--rpm', type=float, default=20.0)
    ap.add_argument('--delay', type=float, default=1.5)
    ap.add_argument('--no-return', action='store_true',
                    help='do not jog back after capture')
    ap.add_argument('--return-wait', type=float, default=8.0)
    a = ap.parse_args()

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('0.0.0.0', a.port))
    s.settimeout(0.05)

    poller = JigPoller(a.jig)
    poller.start()
    time.sleep(0.3)
    start_pos = poller.snapshot()[0]

    t0 = time.time()
    moved = False
    t_cmd = None
    t_reached = None
    target = None
    rows = []
    while time.time() - t0 < a.seconds:
        el = time.time() - t0
        if a.move and not moved and el >= a.delay:
            t_cmd = time.time() - t0
            jp, _, _ = poller.snapshot()
            start_pos = jp
            target = None if jp is None else jp + a.move
            print('CMD', jig_cmd(a.jig, 'MOTOR JOG %.2f SPD=%.1f ACC=50' % (a.move, a.rpm)))
            moved = True
        try:
            data, _ = s.recvfrom(4096)
        except socket.timeout:
            data = None
        if data is None:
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
            jp, jr, jen = poller.snapshot()
            if moved and t_reached is None and jr and jp is not None and \
                    target is not None and abs(jp - target) <= max(1.0, 0.05 * abs(a.move)):
                t_reached = now
            rows.append({
                't_s': round(now, 3),
                'roll_deg': roll, 'pitch_deg': pitch,
                'gx_dps': round(gxd, 4), 'gy_dps': round(gyd, 4),
                'gz_dps': round(gzd, 4),
                'ax_ms2': ax, 'ay_ms2': ay, 'az_ms2': az,
                'mx_uT': mx, 'my_uT': my, 'mz_uT': mz,
                'acc_norm': round(an, 4), 'gyro_norm': round(gn, 3),
                'mag_norm': round(mn, 3),
                'jig_pos_deg': jp, 'jig_reached': jr, 'jig_en': jen,
            })
    poller.stop_ev.set()

    # Assign phases after capture (t_reached is known now).
    for r in rows:
        t = r['t_s']
        if not moved or t_cmd is None or t < t_cmd:
            r['phase'] = 'pre'
        elif t_reached is None or t < t_reached:
            r['phase'] = 'move'
        else:
            r['phase'] = 'post'

    hdr = ['t_s', 'roll_deg', 'pitch_deg', 'gx_dps', 'gy_dps', 'gz_dps',
           'ax_ms2', 'ay_ms2', 'az_ms2', 'mx_uT', 'my_uT', 'mz_uT',
           'acc_norm', 'gyro_norm', 'mag_norm', 'phase',
           'jig_pos_deg', 'jig_reached', 'jig_en']
    with open(a.out, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=hdr)
        w.writeheader()
        for r in rows:
            w.writerow(r)

    if a.move and moved and not a.no_return:
        t_cmd2 = time.time() - t0
        print('RET', jig_cmd(a.jig, 'MOTOR JOG %.2f SPD=%.1f ACC=50' % (-a.move, a.rpm)))
        # wait until jig reports reached near original start
        end = time.time() + a.return_wait
        ok = False
        while time.time() < end:
            jp, jr, _ = poller.snapshot()
            if jr and jp is not None and start_pos is not None and \
                    abs(jp - start_pos) <= max(1.0, 0.05 * abs(a.move)):
                ok = True
                break
            time.sleep(0.1)
        print('RET wait: %s (%.2f s)' % ('reached' if ok else 'timeout',
                                         time.time() - t0 - t_cmd2))

    print('saved %d samples -> %s (%.2f Hz; TLM configured 20 Hz)'
          % (len(rows), a.out, len(rows) / max(a.seconds, 1e-6)))
    if not rows:
        return

    pre = [r for r in rows if r['phase'] == 'pre']
    mov = [r for r in rows if r['phase'] == 'move']
    post = [r for r in rows if r['phase'] == 'post']
    phase_stats(pre, 'pre')
    phase_stats(mov, 'move')
    phase_stats(post, 'post')
    if post and t_reached is not None:
        phase_stats([r for r in post if r['t_s'] - t_reached <= 3.0], 'post 0..3s')
        phase_stats([r for r in post if r['t_s'] - t_reached > 3.0], 'post >3s')

    # gyro bias from pre phase; integrated heading drift during move/post
    if pre:
        bias = sum(r['gz_dps'] for r in pre) / len(pre)
        print('gz static bias (pre) = %.3f deg/s' % bias)
        if mov:
            pk = max(abs(r['gz_dps'] - bias) for r in mov)
            integ = 0.0
            for i in range(1, len(mov)):
                dt = mov[i]['t_s'] - mov[i - 1]['t_s']
                integ += 0.5 * ((mov[i]['gz_dps'] - bias) +
                                (mov[i - 1]['gz_dps'] - bias)) * dt
            print('move: peak |gz-bias| = %.2f deg/s, integrated = %.2f deg' % (pk, integ))
        if post:
            tail = 0.0
            for r in post:
                if abs(r['gz_dps'] - bias) >= 1.0:
                    tail = r['t_s'] - t_reached
            print('post: |gz-bias| stays >= 1 deg/s until %.2f s after t_reached'
                  % tail)
            integ_post = 0.0
            for i in range(1, len(post)):
                dt = post[i]['t_s'] - post[i - 1]['t_s']
                if dt <= 0 or dt > 1.0:
                    continue
                integ_post += 0.5 * ((post[i]['gz_dps'] - bias) +
                                     (post[i - 1]['gz_dps'] - bias)) * dt
            print('post: integrated residual yaw = %.2f deg' % integ_post)


if __name__ == '__main__':
    main()
