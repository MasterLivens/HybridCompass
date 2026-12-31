#!/usr/bin/env python3
"""Rooftop T3/T5/T7 test collector for the test jig + compass (network only).

T3: bidirectional approach / backlash at fixed angles.
T5: dynamic constant-speed rotation at multiple speeds and both directions
    (UDP $HCLP1 high-rate heading + HTTP compass/jig status for reference).
T7: static hold stability / drift at multiple angles.

Raw CSVs are written to test_jig/test_data/ for offline analysis by
rooftop_analyze.py.  Only compact progress/result lines are printed.
"""
import argparse
import csv
import json
import math
import os
import socket
import threading
import time
import urllib.parse
import urllib.request
from bisect import bisect_left

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.normpath(os.path.join(HERE, '..', 'test_data'))


def http_json(url, timeout=2.5):
    last = None
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=timeout) as r:
                return json.load(r)
        except Exception as e:
            last = e
            time.sleep(0.25)
    raise last


def http_text(url, timeout=5.0):
    last = None
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=timeout) as r:
                return r.read().decode('utf-8', 'replace').strip()
        except Exception as e:
            last = e
            time.sleep(0.25)
    raise last


def jcmd(jig, cmd, timeout=6.0):
    return http_text(jig.rstrip('/') + '/cmd?c=' + urllib.parse.quote(cmd), timeout)


def wrap180(d):
    return (d + 180.0) % 360.0 - 180.0


def circ_mean(vals):
    vals = [v for v in vals if v is not None and math.isfinite(v)]
    if not vals:
        return None
    s = sum(math.sin(math.radians(v)) for v in vals)
    c = sum(math.cos(math.radians(v)) for v in vals)
    return math.degrees(math.atan2(s, c)) % 360.0


def jpos(jig):
    d = http_json(jig.rstrip('/') + '/status.json')
    return d.get('m_pos')


def jig_move_to(jig, target, rpm=20.0, timeout=40.0):
    cur = jpos(jig)
    if cur is None:
        raise RuntimeError('jig m_pos unavailable')
    delta = target - cur
    if abs(delta) < 0.08:
        return
    r = jcmd(jig, 'MOTOR JOG %.3f SPD=%.1f ACC=50' % (delta, rpm), timeout=8.0)
    if not r.startswith('OK'):
        raise RuntimeError('move failed: ' + r)
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            d = http_json(jig.rstrip('/') + '/status.json')
        except Exception:
            time.sleep(0.15)
            continue
        p = d.get('m_pos')
        if p is not None and d.get('m_reached') and abs(p - target) < 0.9:
            return
        time.sleep(0.12)
    raise TimeoutError('move timeout target=%.2f cur=%s' % (target, p))


def sample_rows(jig, compass, duration, extra, writer=None, flush_every=20, flush_file=None):
    rows = []
    end = time.time() + duration
    n = 0
    while time.time() < end:
        t = time.time()
        try:
            j = http_json(jig.rstrip('/') + '/status.json', 2.0)
        except Exception:
            j = {}
        try:
            c = http_json(compass.rstrip('/') + '/status.json', 2.0)
        except Exception:
            c = {}
        row = dict(extra)
        row.update({
            't_s': round(t, 3),
            'motor_pos': j.get('m_pos'),
            'm_reached': j.get('m_reached'),
            's_lvl': j.get('s_lvl'),
            'c_src': c.get('src'),
            'c_valid': c.get('valid'),
            'c_fix': c.get('fix'),
            'hdg_true': c.get('hdg_true'),
            'hdg_mag': c.get('hdg_mag'),
            'magcalhd': c.get('magcalhd'),
            'maghdg': c.get('maghdg'),
            'roll': c.get('roll'),
            'pitch': c.get('pitch'),
            'rot': c.get('rot'),
            'qual': c.get('qual'),
            'bl': c.get('bl'),
            'acc': c.get('acc'),
            'B': c.get('B'),
            'nsat': c.get('nsat'),
        })
        if writer is not None:
            writer.writerow(row)
            n += 1
            if n % flush_every == 0 and flush_file is not None:
                flush_file.flush()
        else:
            rows.append(row)
        dt = time.time() - t
        if dt < 0.12:
            time.sleep(0.12 - dt)
    if writer is not None and flush_file is not None:
        flush_file.flush()
    return rows


def write_csv(path, rows, fields):
    with open(path, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=fields, extrasaction='ignore')
        w.writeheader()
        for r in rows:
            w.writerow(r)


# --------------------------------------------------------------------- T3
def collect_t3(jig, compass, outdir, offset=30.0, settle=3.0, dwell=2.5,
               targets=(0.0, 90.0, 180.0, 270.0)):
    start = jpos(jig)
    rows = []
    for ang in targets:
        target = start + ang
        for approach, sign in (('CW', -1.0), ('CCW', +1.0)):
            # approach from the opposite side: CW approach moves +offset to target;
            # CCW approach moves -offset to target.
            if approach == 'CW':
                jig_move_to(jig, target - offset, rpm=20.0)
                jig_move_to(jig, target, rpm=10.0)
            else:
                jig_move_to(jig, target + offset, rpm=20.0)
                jig_move_to(jig, target, rpm=10.0)
            time.sleep(settle)
            rs = sample_rows(jig, compass, dwell, {
                'target_deg': ang, 'approach': approach, 'target_abs': target})
            rows.extend(rs)
            print('T3 target=%6.1f %-3s n=%d' % (ang, approach, len(rs)))
    jig_move_to(jig, start, rpm=20.0)
    fields = ['t_s', 'target_deg', 'approach', 'target_abs', 'motor_pos',
              'm_reached', 's_lvl', 'c_src', 'c_valid', 'c_fix', 'hdg_true',
              'hdg_mag', 'magcalhd', 'maghdg', 'roll', 'pitch', 'rot', 'qual',
              'bl', 'acc', 'B', 'nsat']
    path = os.path.join(outdir, 't3_backlash_samples_20261231.csv')
    write_csv(path, rows, fields)
    print('saved', path, len(rows))
    return path


# --------------------------------------------------------------------- T7
def collect_t7(jig, compass, outdir, hold=60.0, settle=3.0,
               targets=(0.0, 90.0, 180.0, 270.0)):
    start = jpos(jig)
    fields = ['t_s', 'target_deg', 'target_abs', 'hold_s', 'motor_pos',
              'm_reached', 's_lvl', 'c_src', 'c_valid', 'c_fix', 'hdg_true',
              'hdg_mag', 'magcalhd', 'maghdg', 'roll', 'pitch', 'rot', 'qual',
              'bl', 'acc', 'B', 'nsat']
    path = os.path.join(outdir, 't7_static_samples_20261231.csv')
    f = open(path, 'w', newline='')
    writer = csv.DictWriter(f, fieldnames=fields, extrasaction='ignore')
    writer.writeheader()
    total = 0
    for ang in targets:
        target = start + ang
        moved = False
        for attempt in range(3):
            try:
                jig_move_to(jig, target, rpm=30.0, timeout=60.0)
                moved = True
                break
            except Exception as e:
                print('T7 move warn target=%6.1f attempt=%d: %s' % (ang, attempt + 1, e))
                time.sleep(2.0)
        if not moved:
            print('T7 target=%6.1f SKIPPED (move failed)' % ang)
            continue
        time.sleep(settle)
        before = 0
        rs = sample_rows(jig, compass, hold, {
            'target_deg': ang, 'target_abs': target, 'hold_s': hold},
            writer=writer, flush_file=f)
        total += len(rs)
        print('T7 target=%6.1f done' % ang)
    try:
        jig_move_to(jig, start, rpm=30.0, timeout=60.0)
    except Exception as e:
        print('T7 return warn:', e)
    f.close()
    print('saved', path, total)
    return path


# --------------------------------------------------------------------- T5
class PollHistory(threading.Thread):
    def __init__(self, url, period=0.08):
        super().__init__(daemon=True)
        self.url = url
        self.period = period
        self.stop_ev = threading.Event()
        self.hist = []
        self.lock = threading.Lock()

    def run(self):
        while not self.stop_ev.is_set():
            t = time.time()
            try:
                d = http_json(self.url, 2.0)
                with self.lock:
                    self.hist.append((t, d))
            except Exception:
                pass
            self.stop_ev.wait(self.period)

    def snapshot(self):
        with self.lock:
            return list(self.hist)


def parse_hclp1(line):
    if not line.startswith('$HCLP1,'):
        return None
    body = line[1:].split('*')[0]
    p = body.split(',')
    if len(p) < 13:
        return None
    try:
        return {
            'seq': int(p[1]), 't_ms': int(p[2]),
            'valid': int(p[3]), 'fix': int(p[4]), 'mag_valid': int(p[5]),
            'decl_set': int(p[6]), 'src': int(p[7]),
            'hdg_true': float(p[8]), 'hdg_mag': float(p[9]),
            'rot': float(p[10]), 'roll': float(p[11]), 'pitch': float(p[12]),
            'nsat': int(p[16]) if len(p) > 16 else None,
        }
    except (ValueError, IndexError):
        return None


def parse_hclpi(line):
    if not line.startswith('$HCLPI,'):
        return None
    body = line[1:].split('*')[0]
    p = body.split(',')
    if len(p) < 12:
        return None
    try:
        return {
            'hi_roll': float(p[1]), 'hi_pitch': float(p[2]),
            'gx': float(p[3]), 'gy': float(p[4]), 'gz': float(p[5]),
            'ax': float(p[6]), 'ay': float(p[7]), 'az': float(p[8]),
            'mx': float(p[9]), 'my': float(p[10]), 'mz': float(p[11]),
        }
    except (ValueError, IndexError):
        return None


def fetch_cal(compass):
    import re
    cal = http_text(compass.rstrip('/') + '/cmd?c=' + urllib.parse.quote('CAL STATUS'), 5.0)
    cfg = http_text(compass.rstrip('/') + '/cmd?c=' + urllib.parse.quote('CFG'), 5.0)
    out = {'cal_text': cal, 'cfg_text': cfg}
    m = re.search(r'offsets=\(([-0-9.]+),\s*([-0-9.]+),\s*([-0-9.]+)\)', cal)
    if m:
        out['off'] = [float(m.group(i)) for i in (1, 2, 3)]
    m = re.search(r'scales=\(([-0-9.]+),\s*([-0-9.]+),\s*([-0-9.]+)\)', cal)
    if m:
        out['scale'] = [float(m.group(i)) for i in (1, 2, 3)]
    m = re.search(r'MYAW=([-0-9.]+)', cfg)
    if m:
        out['myaw'] = float(m.group(1))
    m = re.search(r'DEC=([-0-9.]+)', cfg)
    if m:
        out['dec'] = float(m.group(1))
    return out


def interp_pos(hist, t):
    if not hist:
        return None, None
    ts = [h[0] for h in hist]
    i = bisect_left(ts, t)
    if i <= 0:
        h = hist[0]
    elif i >= len(hist):
        h = hist[-1]
    else:
        t0, d0 = hist[i - 1]
        t1, d1 = hist[i]
        p0, p1 = d0.get('m_pos'), d1.get('m_pos')
        if p0 is None or p1 is None:
            return None, None
        if t1 > t0:
            f = (t - t0) / (t1 - t0)
            return p0 + (p1 - p0) * f, t1
        return p1, t1
    return h[1].get('m_pos'), h[0]


def nearest_compass(hist, t):
    if not hist:
        return {}, None
    ts = [h[0] for h in hist]
    i = bisect_left(ts, t)
    if i <= 0:
        h = hist[0]
    elif i >= len(hist):
        h = hist[-1]
    else:
        h = hist[i] if abs(hist[i][0] - t) < abs(hist[i - 1][0] - t) else hist[i - 1]
    return h[1], h[0]


def collect_t5(jig, compass, outdir, pc_ip, speeds=(10.0, 20.0, 30.0),
               cycles=2, turns=1.0, pause=2.0, acc=0x32, tag=''):
    # Ensure compass pushes UDP telemetry to this PC.
    r = http_text(compass.rstrip('/') + '/cmd?c=' + urllib.parse.quote(
        'TLM HOST=%s PORT=18100 RATE=20 ON' % pc_ip), 5.0)
    print('TLM:', r.splitlines()[0])

    calinfo = fetch_cal(compass)
    jig_hist = PollHistory(jig.rstrip('/') + '/status.json', 0.08)
    c_hist = PollHistory(compass.rstrip('/') + '/status.json', 0.20)
    jig_hist.start()
    c_hist.start()
    time.sleep(0.5)

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(('0.0.0.0', 18100))
    sock.settimeout(0.03)

    start_pos = jpos(jig)
    segments = []
    rows = []
    seg_id = 0
    t0 = time.time()
    last_hclpi = {}

    for speed in speeds:
        for cyc in range(cycles):
            for label, dbyte in (('CW', 0x00), ('CCW', 0x01)):
                seg_id += 1
                duration = turns * 360.0 / speed
                frame = '01 F6 %02X %02X %02X %02X 00 6B' % (
                    dbyte, int(speed) >> 8, int(speed) & 0xFF, acc)
                resp = jcmd(jig, 'MOTOR RAW ' + frame)
                if 'F6 02' not in resp:
                    print('T5 speed cmd failed:', resp)
                t_cmd = time.time()
                seg = {'id': seg_id, 'speed': speed, 'dir': label,
                       'cycle': cyc + 1, 't_cmd': t_cmd,
                       't_stop': None, 'duration': duration}
                end_t = t_cmd + duration
                while time.time() < end_t:
                    try:
                        data, _ = sock.recvfrom(4096)
                    except socket.timeout:
                        continue
                    now = time.time()
                    rec1 = None
                    rec2 = None
                    for ln in data.decode('ascii', 'replace').split('\r\n'):
                        if ln.startswith('$HCLP1,'):
                            rec1 = parse_hclp1(ln)
                        elif ln.startswith('$HCLPI,'):
                            rec2 = parse_hclpi(ln)
                    if rec2 is not None:
                        last_hclpi = rec2
                    if rec1 is None:
                        continue
                    rec = dict(rec1)
                    if rec2 is not None:
                        rec.update(rec2)
                    elif last_hclpi:
                        rec.update(last_hclpi)
                    rec.update({'t_pc': now, 'seg_id': seg_id,
                                'speed': speed, 'dir': label,
                                'cycle': cyc + 1,
                                'elapsed': now - t_cmd})
                    rows.append(rec)
                stop_resp = jcmd(jig, 'MOTOR STOP')
                seg['t_stop'] = time.time()
                segments.append(seg)
                print('T5 seg=%d speed=%.0f dir=%s cyc=%d rows=%d stop=%s'
                      % (seg_id, speed, label, cyc + 1, len(rows),
                         stop_resp.splitlines()[0][:24]))
                # drain / wait tail; rows during pause not assigned to a run seg
                end_pause = time.time() + pause
                while time.time() < end_pause:
                    try:
                        sock.recvfrom(4096)
                    except socket.timeout:
                        pass

    jig_hist.stop_ev.set()
    c_hist.stop_ev.set()
    sock.close()
    jig_hist.join(timeout=2)
    c_hist.join(timeout=2)
    time.sleep(0.2)
    jh = jig_hist.snapshot()
    ch = c_hist.snapshot()

    # merge UDP rows with nearest/interpolated jig position and nearest HTTP compass
    out = []
    for r in rows:
        jp, jt = interp_pos(jh, r['t_pc'])
        c, ct = nearest_compass(ch, r['t_pc'])
        r2 = dict(r)
        r2.update({
            'jig_pos': jp, 'jig_t': jt,
            'jig_reached': None,
            'magcalhd_http': c.get('magcalhd'),
            'qual_http': c.get('qual'),
            'bl_http': c.get('bl'),
            'acc_http': c.get('acc'),
            'mag_src_http': c.get('src'),
            'mag_fix_http': c.get('fix'),
            'magcal_t': ct,
        })
        out.append(r2)
    fields = ['t_pc', 'seg_id', 'speed', 'dir', 'cycle', 'elapsed',
              'seq', 't_ms', 'valid', 'fix', 'mag_valid', 'decl_set', 'src',
              'hdg_true', 'hdg_mag', 'rot', 'roll', 'pitch', 'nsat',
              'jig_pos', 'jig_t', 'magcalhd_http', 'mag_src_http',
              'mag_fix_http', 'qual_http', 'bl_http', 'acc_http', 'magcal_t',
              'hi_roll', 'hi_pitch', 'gx', 'gy', 'gz', 'ax', 'ay', 'az',
              'mx', 'my', 'mz']
    path = os.path.join(outdir, 't5_dynamic%s_20261231.csv' % tag)
    write_csv(path, out, fields)
    seg_fields = ['id', 'speed', 'dir', 'cycle', 'duration', 't_cmd', 't_stop']
    spath = os.path.join(outdir, 't5_segments%s_20261231.csv' % tag)
    write_csv(spath, segments, seg_fields)
    calpath = os.path.join(outdir, 't5_cal%s_20261231.json' % tag)
    with open(calpath, 'w') as f:
        json.dump(calinfo, f, indent=1)

    # compass HTTP history CSV (for magnetometer dynamic analysis)
    ch_rows = []
    for t, d in ch:
        jp, jt = interp_pos(jh, t)
        ch_rows.append({
            't_pc': t, 'jig_pos': jp, 'jig_t': jt,
            'src': d.get('src'), 'valid': d.get('valid'), 'fix': d.get('fix'),
            'hdg_true': d.get('hdg_true'), 'hdg_mag': d.get('hdg_mag'),
            'magcalhd': d.get('magcalhd'), 'rot': d.get('rot'),
            'roll': d.get('roll'), 'pitch': d.get('pitch'),
            'qual': d.get('qual'), 'bl': d.get('bl'), 'acc': d.get('acc'),
        })
    cfields = ['t_pc', 'jig_pos', 'jig_t', 'src', 'valid', 'fix',
               'hdg_true', 'hdg_mag', 'magcalhd', 'rot', 'roll', 'pitch',
               'qual', 'bl', 'acc']
    cpath = os.path.join(outdir, 't5_compass_http%s_20261231.csv' % tag)
    write_csv(cpath, ch_rows, cfields)

    # return motor to start (net drift compensation)
    try:
        jig_move_to(jig, start_pos, rpm=30.0, timeout=60.0)
    except Exception as e:
        print('T5 return move warn:', e)
    print('saved', path, len(out), spath, cpath, len(ch_rows))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--test', choices=('t3', 't5', 't7', 'all'), default='all')
    ap.add_argument('--jig', default='http://10.11.71.104')
    ap.add_argument('--compass', default='http://10.11.71.244')
    ap.add_argument('--outdir', default=DATA)
    ap.add_argument('--pc-ip', default='10.11.71.5')
    ap.add_argument('--hold', type=float, default=60.0)
    ap.add_argument('--cycles', type=int, default=2)
    ap.add_argument('--turns', type=float, default=1.0)
    ap.add_argument('--speeds', default='10,20,30')
    ap.add_argument('--tag', default='')
    ap.add_argument('--acc', type=lambda x: int(x, 0), default=0x32)
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    if a.test in ('t3', 'all'):
        collect_t3(a.jig, a.compass, a.outdir)
    if a.test in ('t5', 'all'):
        speeds = tuple(float(x) for x in a.speeds.split(',') if x.strip())
        tag = ('_' + a.tag) if a.tag else ''
        collect_t5(a.jig, a.compass, a.outdir, a.pc_ip, speeds=speeds,
                   cycles=a.cycles, turns=a.turns, acc=a.acc, tag=tag)
    if a.test in ('t7', 'all'):
        collect_t7(a.jig, a.compass, a.outdir, hold=a.hold)


if __name__ == '__main__':
    main()
