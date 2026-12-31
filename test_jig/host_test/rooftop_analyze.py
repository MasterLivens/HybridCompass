#!/usr/bin/env python3
"""Analyze rooftop T3/T5/T7 CSVs collected by rooftop_tests.py."""
import csv
import math
import os
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.normpath(os.path.join(HERE, '..', 'test_data'))


def wrap180(d):
    return (d + 180.0) % 360.0 - 180.0


def num(v):
    if v is None:
        return None
    if isinstance(v, (int, float)):
        return float(v) if math.isfinite(float(v)) else None
    s = str(v).strip()
    if s == '' or s.lower() in ('nan', 'none', 'null'):
        return None
    try:
        x = float(s)
        return x if math.isfinite(x) else None
    except ValueError:
        return None


def truthy(v):
    return str(v).strip().lower() in ('1', 'true', 'yes')


def circ_mean(vals):
    vals = [v for v in vals if v is not None]
    if not vals:
        return None
    s = sum(math.sin(math.radians(v)) for v in vals)
    c = sum(math.cos(math.radians(v)) for v in vals)
    return math.degrees(math.atan2(s, c)) % 360.0


def unwrap(vals):
    out = []
    prev = None
    for v in vals:
        if v is None:
            continue
        if prev is None:
            out.append(v)
        else:
            out.append(out[-1] + wrap180(v - prev))
        prev = v
    return out


def linfit(x, y):
    n = len(x)
    if n < 2:
        return (float('nan'), float('nan'))
    mx = sum(x) / n
    my = sum(y) / n
    sxx = sum((a - mx) ** 2 for a in x)
    if sxx <= 0:
        return (float('nan'), my)
    sxy = sum((x[i] - mx) * (y[i] - my) for i in range(n))
    b = sxy / sxx
    return (b, my - b * mx)


def load_csv(name):
    with open(os.path.join(DATA, name), encoding='utf-8') as f:
        return list(csv.DictReader(f))


def stat(vals):
    vals = [v for v in vals if v is not None]
    if not vals:
        return (None, None, None, 0)
    m = sum(vals) / len(vals)
    sd = math.sqrt(sum((v - m) ** 2 for v in vals) / len(vals))
    return (m, sd, max(vals) - min(vals), len(vals))


# --------------------------------------------------------------------- T3
def analyze_t3():
    rows = load_csv('t3_backlash_samples_20261231.csv')
    groups = defaultdict(list)
    for r in rows:
        ang = num(r.get('target_deg'))
        app = r.get('approach')
        if ang is None or app not in ('CW', 'CCW'):
            continue
        groups[(ang, app)].append(r)
    print('\n=== T3 bidirectional backlash ===')
    print('target   app   n  pos_deg   true_mean  magcal_mean  fix_ok  qual  bl_m  acc')
    res = {}
    for (ang, app) in sorted(groups):
        rs = groups[(ang, app)]
        pos = [num(r.get('motor_pos')) for r in rs]
        tv = [num(r.get('hdg_true')) for r in rs
              if truthy(r.get('c_valid')) and truthy(r.get('c_fix'))]
        mv = [num(r.get('magcalhd')) for r in rs]
        qv = [num(r.get('qual')) for r in rs if num(r.get('qual')) is not None]
        bv = [num(r.get('bl')) for r in rs if num(r.get('bl')) is not None]
        av = [num(r.get('acc')) for r in rs if num(r.get('acc')) is not None]
        posm = stat(pos)[0]
        tm = circ_mean(tv)
        mm = circ_mean(mv)
        res[(ang, app)] = (posm, tm, mm)
        print('%6.1f %-4s %2d %8.3f %10s %12s %6d %5s %5s %5s' % (
            ang, app, len(rs), posm if posm is not None else float('nan'),
            ('%.3f' % tm) if tm is not None else '--',
            ('%.3f' % mm) if mm is not None else '--', len(tv),
            '%.2f' % (sum(qv)/len(qv)) if qv else '--',
            '%.3f' % (sum(bv)/len(bv)) if bv else '--',
            '%.2f' % (sum(av)/len(av)) if av else '--'))
    print('hysteresis (CCW - CW):')
    ht, hm, hp = [], [], []
    for ang in sorted(set(k[0] for k in res)):
        if (ang, 'CW') not in res or (ang, 'CCW') not in res:
            continue
        pc, tc, mc = res[(ang, 'CW')]
        pcc, tcc, mcc = res[(ang, 'CCW')]
        ht_v = wrap180(tcc - tc) if (tc is not None and tcc is not None) else None
        hm_v = wrap180(mcc - mc) if (mc is not None and mcc is not None) else None
        hp_v = wrap180(pcc - pc) if (pc is not None and pcc is not None) else None
        ht.append(ht_v); hm.append(hm_v); hp.append(hp_v)
        print('  %6.1f true=%s magcal=%s motor=%s' % (
            ang,
            '%7.3f' % ht_v if ht_v is not None else '   --',
            '%7.3f' % hm_v if hm_v is not None else '   --',
            '%7.3f' % hp_v if hp_v is not None else '   --'))
    def rms(vals):
        vals = [v for v in vals if v is not None]
        return math.sqrt(sum(v*v for v in vals)/len(vals)) if vals else float('nan')
    print('T3 summary: hyst_true RMS=%.3f max=%.3f | hyst_magcan RMS=%.3f max=%.3f | motor_hyst RMS=%.3f max=%.3f' % (
        rms(ht), max((abs(v) for v in ht if v is not None), default=float('nan')),
        rms(hm), max((abs(v) for v in hm if v is not None), default=float('nan')),
        rms(hp), max((abs(v) for v in hp if v is not None), default=float('nan'))))


# --------------------------------------------------------------------- T7
def analyze_t7():
    rows = load_csv('t7_static_samples_20261231.csv')
    groups = defaultdict(list)
    for r in rows:
        ang = num(r.get('target_deg'))
        if ang is not None:
            groups[ang].append(r)
    print('\n=== T7 static hold (60 s targets) ===')
    print('target n_tot n_gnss  n_mag  true_mean  true_std true_p2p drift_deg/min | mag_mean mag_std mag_p2p drift_deg/min | roll_std pitch_std rot_std | qual bl acc')
    for ang in sorted(groups):
        rs = groups[ang]
        tmin = min((num(r.get('t_s')) for r in rs if num(r.get('t_s')) is not None),
                   default=0.0)
        tv = [(num(r.get('t_s')), num(r.get('hdg_true'))) for r in rs
              if num(r.get('t_s')) is not None and num(r.get('t_s')) - tmin >= 5.0
              and truthy(r.get('c_valid')) and truthy(r.get('c_fix')) and num(r.get('hdg_true')) is not None]
        mv = [(num(r.get('t_s')), num(r.get('magcalhd'))) for r in rs
              if num(r.get('t_s')) is not None and num(r.get('t_s')) - tmin >= 5.0
              and num(r.get('magcalhd')) is not None]
        def metrics(pairs):
            if len(pairs) < 2:
                return None
            t0 = pairs[0][0]
            t = [p[0] - t0 for p in pairs]
            raw = [p[1] for p in pairs]
            ref = raw[0]
            adj = [wrap180(v - ref) for v in raw]
            med = sorted(adj)[len(adj) // 2]
            keep_i = [i for i, v in enumerate(adj) if abs(v - med) <= 2.5]
            n_out = len(adj) - len(keep_i)
            if len(keep_i) < 2:
                return None
            ta = [t[i] for i in keep_i]
            va = [adj[i] for i in keep_i]
            m, sd, p2p, n = stat(va)
            slope, _ = linfit(ta, va)
            return (len(adj), n_out, circ_mean(raw), sd, p2p, slope * 60.0)
        mt = metrics(tv)
        mm = metrics(mv)
        roll = [num(r.get('roll')) for r in rs if num(r.get('roll')) is not None]
        pitch = [num(r.get('pitch')) for r in rs if num(r.get('pitch')) is not None]
        rot = [num(r.get('rot')) for r in rs if num(r.get('rot')) is not None]
        q = [num(r.get('qual')) for r in rs if num(r.get('qual')) is not None]
        bl = [num(r.get('bl')) for r in rs if num(r.get('bl')) is not None]
        ac = [num(r.get('acc')) for r in rs if num(r.get('acc')) is not None]
        def fm(v, fmt='%.3f'):
            return (fmt % v) if v is not None and math.isfinite(v) else '--'
        print('%6.1f %5d %6d(out%d) %5d(out%d) %s %s %s %s | %s %s %s %s | %s %s %s | %s %s %s' % (
            ang, len(rs), len(tv), mt[1] if mt else 0, len(mv), mm[1] if mm else 0,
            fm(mt[2] if mt else None), fm(mt[3] if mt else None),
            fm(mt[4] if mt else None), fm(mt[5] if mt else None, '%+.4f'),
            fm(mm[2] if mm else None), fm(mm[3] if mm else None),
            fm(mm[4] if mm else None), fm(mm[5] if mm else None, '%+.4f'),
            fm(stat(roll)[1]), fm(stat(pitch)[1]), fm(stat(rot)[1]),
            fm(sum(q)/len(q) if q else None, '%.2f'), fm(sum(bl)/len(bl) if bl else None),
            fm(sum(ac)/len(ac) if ac else None, '%.2f')))


# --------------------------------------------------------------------- T5
def segment_metrics(pts):
    """pts: list of (t, heading_deg, jig_pos_deg). Returns dict or None."""
    if len(pts) < 5:
        return None
    t = [p[0] for p in pts]
    h_raw = [p[1] for p in pts]
    p_raw = [p[2] for p in pts]
    h_un = unwrap(h_raw)
    t0 = t[0]
    tt = [x - t0 for x in t]
    rh, _ = linfit(tt, h_un)
    rp, _ = linfit(tt, p_raw)
    # fit heading as linear function of motor position
    b, a = linfit(p_raw, h_un)
    resid = [h_un[i] - (a + b * p_raw[i]) for i in range(len(pts))]
    m, sd, p2p, n = stat(resid)
    maxabs = max((abs(v) for v in resid), default=float('nan'))
    # absolute offset between heading and table angle: compute per-sample
    # difference first (both wrap through 360 during a full turn), then average.
    ds = [wrap180(h_raw[i] - p_raw[i]) for i in range(len(pts))]
    d = circ_mean(ds)
    return {'n': len(pts), 'rate_h': rh, 'rate_p': rp,
            'slope_hp': b, 'res_rms': math.sqrt(sum(v*v for v in resid)/len(resid)),
            'res_max': maxabs, 'd': d}


def analyze_t5(tag=''):
    segs = {int(float(r['id'])): r for r in load_csv('t5_segments%s_20261231.csv' % tag)}
    for r in segs.values():
        for k in ('speed', 'duration', 't_cmd', 't_stop', 'cycle'):
            r[k] = float(r[k])
    dyn = load_csv('t5_dynamic%s_20261231.csv' % tag)
    print('\n=== T5 dynamic GNSS (UDP $HCLP1) & magnetometer (HTTP) ===')
    print('seg spd dir cyc | GNSS n rate_h rate_jig ratio slope res_rms res_max d_off | MAG n rate_h rate_jig ratio slope res_rms res_max d_off')
    # collect per-segment points for GNSS and magnetometer
    http = load_csv('t5_compass_http%s_20261231.csv' % tag)
    by_seg_gnss = defaultdict(list)
    by_seg_mag = defaultdict(list)
    for r in dyn:
        sid = int(float(r['seg_id']))
        seg = segs.get(sid)
        if not seg:
            continue
        el = num(r.get('elapsed'))
        if el is None or el < 1.2 or el > seg['duration'] - 0.4:
            continue
        if num(r.get('src')) != 1 or not truthy(r.get('fix')) or not truthy(r.get('valid')):
            continue
        h = num(r.get('hdg_true')); p = num(r.get('jig_pos')); t = num(r.get('t_pc'))
        if h is None or p is None or t is None:
            continue
        by_seg_gnss[sid].append((t, h, p))
    for r in http:
        t = num(r.get('t_pc'))
        p = num(r.get('jig_pos'))
        h = num(r.get('magcalhd'))
        if t is None or p is None or h is None:
            continue
        sid = None
        for k, seg in segs.items():
            if seg['t_cmd'] + 1.2 <= t <= seg['t_stop'] - 0.4:
                sid = k
                break
        if sid is not None:
            by_seg_mag[sid].append((t, h, p))

    # per speed lag from direction pairs
    lag_gnss = defaultdict(list)
    lag_mag = defaultdict(list)
    rows_out = []
    for sid in sorted(segs):
        seg = segs[sid]
        g = segment_metrics(sorted(by_seg_gnss.get(sid, [])))
        m = segment_metrics(sorted(by_seg_mag.get(sid, [])))
        rows_out.append((sid, seg, g, m))

        def show(x, rate_p):
            if not x:
                return '--'
            ratio = x['rate_h'] / x['rate_p'] if x['rate_p'] else float('nan')
            return '%d %.3f %+.3f %+.3f %.3f %+.3f %.3f %+.3f' % (
                x['n'], x['rate_h'], rate_p, ratio, x['slope_hp'],
                x['res_rms'], x['res_max'], x['d'])
        def short(x, rate_p):
            if not x:
                return '  --  '
            ratio = x['rate_h'] / x['rate_p'] if x['rate_p'] else float('nan')
            return '%4d %6.3f %6.3f %6.3f %6.4f %6.3f %6.3f %+7.2f' % (
                x['n'], x['rate_h'], rate_p, ratio, x['slope_hp'],
                x['res_rms'], x['res_max'], x['d'])
        print('%3d %3.0f %-3s %d | %s | %s' % (
            sid, seg['speed'], seg['dir'], int(seg['cycle']),
            short(g, seg['speed'] if seg['dir'] == 'CW' else -seg['speed']),
            short(m, seg['speed'] if seg['dir'] == 'CW' else -seg['speed'])))

    def summarize(name, metrics_by_seg, lag_d):
        print('--- %s summary ---' % name)
        by_speed = defaultdict(list)
        for sid, seg, g, m in rows_out:
            x = metrics_by_seg(g, m)
            if not x:
                continue
            cmd_rate = seg['speed'] if seg['dir'] == 'CW' else -seg['speed']
            ratio = x['rate_h'] / cmd_rate if cmd_rate else float('nan')
            by_speed[seg['speed']].append((seg['dir'], ratio, x['slope_hp'],
                                           x['res_rms'], x['res_max'], x['d'],
                                           seg['cycle']))
        for sp in sorted(by_speed):
            vals = by_speed[sp]
            ratios = [v[1] for v in vals if math.isfinite(v[1])]
            slopes = [v[2] for v in vals if math.isfinite(v[2])]
            rr = [v[3] for v in vals if math.isfinite(v[3])]
            rm = [v[4] for v in vals if math.isfinite(v[4])]
            cw = [v[5] for v in vals if v[0] == 'CW' and math.isfinite(v[5])]
            ccw = [v[5] for v in vals if v[0] == 'CCW' and math.isfinite(v[5])]
            if cw and ccw:
                dcw = circ_mean(cw)
                dccw = circ_mean(ccw)
                lag = wrap180(dccw - dcw) / (2.0 * sp)
                lag_d[sp] = lag
            else:
                lag = None
            print('speed=%2.0f rpm: nseg=%d ratio_mean=%s ratio_range=[%s,%s] slope_mean=%s res_rms=%.3f res_max=%.3f lag=%s' % (
                sp, len(vals),
                '%.4f' % (sum(ratios)/len(ratios)) if ratios else '--',
                '%.4f' % min(ratios) if ratios else '--',
                '%.4f' % max(ratios) if ratios else '--',
                '%.4f' % (sum(slopes)/len(slopes)) if slopes else '--',
                (sum(rr)/len(rr)) if rr else float('nan'),
                max(rm) if rm else float('nan'),
                ('%+.1f ms' % (lag * 1000.0)) if lag is not None else '--'))

    summarize('GNSS', lambda g, m: g, lag_gnss)
    summarize('MAG', lambda g, m: m, lag_mag)


if __name__ == '__main__':
    tag = ('_' + sys.argv[1]) if len(sys.argv) > 1 else ''
    if tag:
        analyze_t5(tag)
    else:
        analyze_t3()
        analyze_t5()
        analyze_t7()
