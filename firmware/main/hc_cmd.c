/**
 * hc_cmd.c — text command interpreter (see PROTOCOL.md).
 *
 * Deliberately free of sockets and HTTP so it can be unit-tested on the host and
 * reused from the UDP server, the Web UI and the NMEA0183 UART. Anything that
 * touches the network lives in hc_udp.c / hc_web.c.
 *
 * Safety notes:
 *  - every SET goes through hc_cfg_sanitize() before it is saved, so a typo from
 *    a socket cannot hand nonsense to the carrier-phase search;
 *  - commands that change a mounting angle take effect on the next measurement,
 *    they never re-publish a heading by themselves;
 *  - REBOOT / FACTORYRESET answer first and only then restart, so the requester
 *    sees the confirmation.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "gnss_rx.h"
#include "hc_board.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_log.h"
#include "hc_ota.h"
#include "hc_capture.h" /* Codex 2026-12-05 */
#include "hc_pps.h"
#include "hc_types.h"
#include "imu_mag.h"
#include "nav_out.h"
#include "solver.h"

/* The network carriers are always linked (hc_udp.c / hc_web.c need nothing but
 * lwIP), and hc_wifi.c compiles in every configuration, so the command layer
 * talks to them unconditionally and reports honestly when they are idle. */
#include "hc_udp.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "hc_tlm.h"

#define HC_FW_VERSION "0.6.0-bench"
static const char *TAG = "cmd";

/* ------------------------------------------------------------------ output */
typedef struct {
    char  *p;
    size_t n;
    size_t cap;
    bool   trunc;
} out_t;

/* Codex review 2026-12-05: check every diagnostic format at compile time. */
static void app(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void app(out_t *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int room = (o->cap > o->n) ? (int)(o->cap - o->n) : 0;
    const int w = vsnprintf(o->p ? o->p + o->n : NULL, (size_t)room, fmt, ap);
    va_end(ap);
    if (w < 0) {
        o->trunc = true;
        return;
    }
    if ((size_t)w >= (size_t)room) {
        o->trunc = true;
        o->n = o->cap ? o->cap - 1 : 0;
        return;
    }
    o->n += (size_t)w;
}

static void ok(out_t *o, const char *what)  { app(o, "OK %s\r\n", what); }
static void err(out_t *o, const char *why)  { app(o, "ERR %s\r\n", why); }

/* ------------------------------------------------------------------ helpers */
static char *ltrim(char *s)
{
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    return s;
}

/** Case-insensitive word match at the start of s; returns the rest after the
 *  word (already skipped) or NULL. */
static const char *word(const char *s, const char *w)
{
    size_t i = 0;
    while (w[i] && s[i] && toupper((unsigned char)s[i]) == toupper((unsigned char)w[i])) {
        i++;
    }
    if (w[i] != '\0') {
        return NULL;
    }
    /* A keyword may be followed by whitespace or by '=': the grammar uses
     * 'TLM HOST=192.168.1.20' and 'WIFI SSID=bench', where the value is glued
     * to the key. Without this, every KEY=VALUE argument silently failed. */
    if (s[i] != '\0' && !isspace((unsigned char)s[i]) && s[i] != '=') {
        return NULL;
    }
    return ltrim((char *)s + i);
}

static bool parse_num(const char *tok, float *v)
{
    if (!tok) {
        return false;
    }
    char *end = NULL;
    const float x = strtof(tok, &end);
    if (end == tok) {
        return false;
    }
    while (end && *end && isspace((unsigned char)*end)) {
        end++;
    }
    if (end && *end) {
        return false;                      /* trailing junk = typo, refuse it */
    }
    if (!isfinite(x)) {
        return false;
    }
    *v = x;
    return true;
}

const char *hc_cmd_version_string(void)
{
    static char v[80];
    if (!v[0]) {
        snprintf(v, sizeof v, "HybridCompass fw %s (idf %s)", HC_FW_VERSION, esp_get_idf_version());
    }
    return v;
}

/* -------------------------------------------------------------- parameter set */
typedef struct {
    const char *key;
    float      *slot;
    float       scale;        /* value on the wire = slot * scale             */
    const char *unit;
    const char *what;
} param_t;

static const param_t kParams[] = {
    { "L",    &g_cfg.baseline_m,        1000.0f, "mm",  "baseline length"        },
    { "HOF",  &g_cfg.heading_offset_deg,   1.0f, "deg", "baseline-to-bow offset" },
    { "MYAW", &g_cfg.mag_yaw_deg,          1.0f, "deg", "compass X-axis yaw"     },
    { "MRR",  &g_cfg.mount_roll_deg,       1.0f, "deg", "mount roll offset"      },
    { "MRP",  &g_cfg.mount_pitch_deg,      1.0f, "deg", "mount pitch offset"     },
    { "DEC",  &g_cfg.declination_deg,      1.0f, "deg", "magnetic declination"   },
};

static const param_t *find_param(const char *key)
{
    for (size_t i = 0; i < sizeof kParams / sizeof kParams[0]; i++) {
        if (strcasecmp(key, kParams[i].key) == 0) {
            return &kParams[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------- verbs */
/* Defined with the Wi-Fi verbs below, used by CFG/STAT/NET as well. */
static const char *mode_name(int m);
static const char *tlm_target_str(void);
static void wifi_report(out_t *o, const char *prefix);
static void cmd_ip(out_t *o);

static void cmd_cfg(out_t *o)
{
    app(o, "CFG L=%.3f m (NVS bl)\r\n", (double)g_cfg.baseline_m);
    app(o, "CFG HOF=%.2f deg  MYAW=%.2f deg  MRR=%+.2f deg  MRP=%+.2f deg\r\n",
        (double)g_cfg.heading_offset_deg, (double)g_cfg.mag_yaw_deg,
        (double)g_cfg.mount_roll_deg, (double)g_cfg.mount_pitch_deg);
    app(o, "CFG DEC=%.2f deg (%s)  MAGCAL=%s  N2K SA=%u  NMEA0183=%lu baud\r\n",
        (double)g_cfg.declination_deg, g_cfg.declination_set ? "set" : "UNSET",
        g_cfg.mag_calibrated ? "yes" : "no",
        (unsigned)g_cfg.n2k_src_addr, (unsigned long)g_cfg.nmea0183_baud);
    for (size_t i = 0; i < sizeof kParams / sizeof kParams[0]; i++) {
        app(o, "  SET %s=%.2f %s   # %s\r\n", kParams[i].key,
            (double)(*kParams[i].slot * kParams[i].scale), kParams[i].unit, kParams[i].what);
    }
    app(o, "CFG net role=%s  STA ssid='%s' sip='%s'  AP ssid='%s' pass=%s ch=%u\r\n",
        mode_name(hc_cfg_wifi_role()), g_cfg.wifi_ssid, g_cfg.static_ip,
        g_cfg.ap_ssid[0] ? g_cfg.ap_ssid : CONFIG_HC_AP_SSID,
        g_cfg.ap_pass[0] ? "set" : "OPEN", (unsigned)g_cfg.ap_channel);
    app(o, "CFG net max TX power=%u (0.25 dBm steps, 0 = driver default)\r\n",
        (unsigned)g_cfg.max_tx_power);
    app(o, "CFG TLM=%s host='%s' port=%u rate=%u Hz  CMD port=%u  WEB port=%u  radio in build=%s\r\n",
        g_cfg.tlm_enabled ? "on" : "off",
        g_cfg.tlm_host[0] ? g_cfg.tlm_host : "(auto: first station on our AP)",
        (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
        (unsigned)g_cfg.cmd_port, (unsigned)g_cfg.web_port,
#ifdef CONFIG_HC_ENABLE_WIFI
        "yes"
#else
        "no - WIFI MODE needs a rebuild, everything else still stores"
#endif
        );
}

static void cmd_stat(out_t *o)
{
    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();
    const hc_sensor_stat_t *s = hc_sensors_status();
    const hc_pps_stat_t *p1 = hc_pps_status(0), *p2 = hc_pps_status(1);

    app(o, "STAT up=%llds src=%s valid=%d hdg_true=%s hdg_mag=%.2f roll=%+.2f pitch=%+.2f rot=%+.3f deg/s\r\n",
        (long long)(esp_timer_get_time() / 1000000LL),
        n.src == HC_SRC_GNSS ? "GNSS" : (n.src == HC_SRC_MAG ? "MAG" :
        (n.src == HC_SRC_EKF ? "EKF-hold" : "NONE")),
        n.valid ? 1 : 0,
        isfinite(n.heading_true_deg) ? "yes" : "suppressed",
        (double)n.heading_mag_deg, (double)n.roll_deg, (double)n.pitch_deg,
        (double)(n.rot_rads * HC_RAD2DEG));
    app(o, "STAT fix=%s rms=%.4f cyc dd_sigma=%.4f nsat=%d ndd=%d nchan=%d inl=%d out=%d worst=%.3f\r\n",
        d.fix ? "FIXED" : "float", (double)d.rms_cycles, (double)d.dd_sigma_cycles,
        d.n_sat, d.n_dd, d.n_chan_in, d.n_inlier, d.n_outlier, (double)d.worst_res_cycles);
    app(o, "STAT funnel: %d raw -> %d snr/lock -> %d paired -> %d look-angle -> %d above mask\r\n",
        d.n_chan_in, d.n_snr_ok, d.n_pair_ok, d.n_geo_ok, d.n_elev_ok);
    app(o, "STAT imu=%s mag=%s |B|=%.1f uT magT=%.1f C maghdg=%.2f cal=%s(n=%lu)\r\n",
        s->whoami_txt[0] ? s->whoami_txt : "none", s->mag_present ? "MMC5983MA" : "none",
        (double)sqrtf(s->mag_last[0] * s->mag_last[0] + s->mag_last[1] * s->mag_last[1] +
                      s->mag_last[2] * s->mag_last[2]),
        (double)s->mag_temp_c,
        (double)hc_solver_diag().mag_heading_raw_deg,
        g_cfg.cal_running ? "RUNNING" : (g_cfg.mag_calibrated ? "stored" : "none"),
        (unsigned long)g_cfg.cal_n);
    app(o, "STAT gnss a1 rx=%lu raw=%u ckerr=%u | a2 rx=%lu raw=%u ckerr=%u\r\n",
        (unsigned long)g_gnss[0].n_bytes, (unsigned)g_gnss[0].n_raw, (unsigned)g_gnss[0].n_ckerr,
        (unsigned long)g_gnss[1].n_bytes, (unsigned)g_gnss[1].n_raw, (unsigned)g_gnss[1].n_ckerr);
    app(o, "STAT pps a1 %s edges=%u jit=%ld ns | a2 %s edges=%u jit=%ld ns | skew=%ld ns\r\n",
        p1->locked ? "LOCK" : "free", (unsigned)p1->n_edges, (long)p1->jitter_ns,
        p2->locked ? "LOCK" : "free", (unsigned)p2->n_edges, (long)p2->jitter_ns,
        (long)p1->skew_ns);
    {   /* Can these two receivers' carrier phases be differenced at all?  The
         * pairing key is the locally captured 1PPS edge, not each receiver's
         * private epoch counter (hc_timebase.h).  Reachable over the 0183 port,
         * which is how this is read when the console USB is not plugged in. */
        hc_pair_diag_t pd;
        hc_gnss_pair_diag(&pd);
        app(o, "STAT time pair=%s key=%s dt_1pps=%+.3f ms edge_diff=%ld"
              " dt_epoch=%+.1f ms (%lu epoch pairs / %lu refused)\r\n",
            pd.why, pd.used_pps ? "1PPS" : "none", (double)pd.dt_pps_ms, pd.edge_diff,
            (double)(pd.dt_s * 1000.0), (unsigned long)pd.n_ok, (unsigned long)pd.n_fail);
        app(o, "STAT time epoch-base a1 %s (%lu ok / %lu bad, resid %+.1f ms,"
              " block %+.0f ms after pulse)\r\n"
              "              a2 %s (%lu ok / %lu bad, resid %+.1f ms,"
              " block %+.0f ms after pulse)\r\n",
            pd.lock1 ? "follows its 1PPS" : "NOT locked to its 1PPS",
            (unsigned long)pd.lock_ok1, (unsigned long)pd.lock_bad1,
            (double)pd.resid1_ms, (double)pd.emit1_ms,
            pd.lock2 ? "follows its 1PPS" : "NOT locked to its 1PPS",
            (unsigned long)pd.lock_ok2, (unsigned long)pd.lock_bad2,
            (double)pd.resid2_ms, (double)pd.emit2_ms);
    }
    for (int a = 0; a < 2; a++) {
        hd_pos_t p;
        int age = 0;
        if (hc_gnss_position(a, &p, 0, &age)) {
            app(o, "STAT pos a%d: %.7f%c %.7f%c  ell %.1f m  MSL %.1f m  +-%.1f/%.1f m  %d ms ago\r\n",
                a + 1, fabs(p.lat_deg), (p.lat_deg < 0.0) ? 'S' : 'N',
                fabs(p.lon_deg), (p.lon_deg < 0.0) ? 'W' : 'E',
                (double)p.alt_m, (double)p.hmsl_m, (double)p.hacc_m, (double)p.vacc_m, age);
        } else {
            app(o, "STAT pos a%d: no fix\r\n", a + 1);
        }
    }
    app(o, "STAT bus N2K tx=%lu err=%lu | 0183 tx=%lu rx=%lu cmd=%lu\r\n",
        (unsigned long)hc_n2k_tx_frames(), (unsigned long)hc_n2k_tx_errors(),
        (unsigned long)hc_nmea0183_tx_lines(), (unsigned long)hc_nmea0183_rx_bytes(),
        (unsigned long)hc_nmea0183_cmd_count());
    {
        char seen[240];
        hc_gnss_seen_ids(0, seen, sizeof seen);
        app(o, "STAT msg a1: %s\r\n", seen[0] ? seen : "(nothing yet)");
    }
    {
        hc_wifi_stat_t w;
        hc_wifi_status(&w);
        app(o, "STAT net role=%s running=%s ip=%s ch=%d rssi=%d ap_clients=%d | web=%s | "
               "tlm pkts=%lu bytes=%lu -> %s:%u @%u Hz | cmds=%lu\r\n",
            mode_name(hc_cfg_wifi_role()), mode_name(w.mode), w.ip, w.channel, w.rssi, w.ap_clients,
            hc_web_running() ? "up" : "down",
            (unsigned long)hc_udp_tx_packets(), (unsigned long)hc_udp_tx_bytes(),
            tlm_target_str(), (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
            (unsigned long)hc_udp_cmd_count());
    }
}

static void cmd_sv(out_t *o, int ant)
{
    static hc_epoch_t ep;                 /* ~5 kB: never put this on a stack */
    if (!hc_gnss_snapshot(ant, &ep)) {
        err(o, "no epoch from that antenna yet (check the UART and the rawx stream)");
        return;
    }
    app(o, "SV ant=%d epoch=%.3f s  %d space vehicle(s) with look angles, %d raw channel(s)\r\n",
        ant, ep.t_epoch, ep.ngeo, ep.nchan);
    for (int i = 0; i < ep.ngeo; i++) {
        /* attach the raw channel of the same vehicle when there is one */
        int snr = -1, lock = -1;
        float carr = 0.0f;
        for (int j = 0; j < ep.nchan; j++) {
            if (ep.chan[j].key == ep.geo[i].key) {
                snr = ep.chan[j].snr;
                lock = ep.chan[j].lock;
                carr = ep.chan[j].carr_frac;
                break;
            }
        }
        app(o, "SV %3u El %+3d Az %+6.1f C/N0 %3u snr %3d lock %3d carr %.4f PR %.1f km\r\n",
            ep.geo[i].key, ep.geo[i].elev, (double)ep.geo[i].azim, ep.geo[i].cno,
            snr, lock, (double)carr, (double)(ep.geo[i].pseudorange / 1000.0));
        if (o->trunc) {
            app(o, "SV ... truncated: ask for fewer satellites or use the UDP stream\r\n");
            return;
        }
    }
}

static void cmd_imu(out_t *o)
{
    const hc_nav_t n = hc_solver_nav();
    const hc_sensor_stat_t *s = hc_sensors_status();
    app(o, "IMU roll=%+.3f pitch=%+.3f heading=%s deg rot=%+.4f deg/s\r\n",
        (double)n.roll_deg, (double)n.pitch_deg,
        isfinite(n.heading_true_deg) ? "true" : "suppressed",
        (double)(n.rot_rads * HC_RAD2DEG));
    app(o, "IMU mag uT: %+.2f %+.2f %+.2f (raw compass %.2f deg)  die temp %.1f C  set/reset %lu\r\n",
        (double)s->mag_last[0], (double)s->mag_last[1], (double)s->mag_last[2],
        (double)hc_solver_diag().mag_heading_raw_deg, /* Codex review 2026-12-05: missing vararg */
        (double)s->mag_temp_c, (unsigned long)s->n_setreset);
    app(o, "IMU read errors: imu=%lu mag=%lu\r\n",
        (unsigned long)s->n_imu_read_err, (unsigned long)s->n_mag_read_err);
}

/* ------------------------------------------------------ key=value parsing */
/* PROTOCOL.md grammar: one line, space-separated tokens, values may not contain
 * spaces. Keeping the scanner in one place is what makes 'TLM HOST=... RATE=5'
 * and 'WIFI SSID=... PASS=...' behave identically. */
static const char *kv(const char *p, const char *key, char *val, size_t cap)
{
    const size_t klen = strlen(key);
    size_t i = 0;
    while (i < klen && p[i] != 0 && toupper((unsigned char)p[i]) == toupper((unsigned char)key[i])) {
        i++;
    }
    if (i != klen || p[i] != '=') {
        return NULL;
    }
    const char *v = p + klen + 1;
    size_t n = 0;
    while (v[n] != 0 && !isspace((unsigned char)v[n]) && n + 1 < cap) {
        val[n] = v[n];
        n++;
    }
    val[n] = 0;
    const char *e = v + n;
    while (*e != 0 && isspace((unsigned char)*e)) {
        e++;
    }
    return e;
}

static const char *num_at(const char *p, const char *key, float *v)
{
    char tok[24];
    const char *next = kv(p, key, tok, sizeof tok);
    if (next == NULL || !parse_num(tok, v)) {
        return NULL;
    }
    return next;
}

static void cmd_tlm(out_t *o, const char *rest)
{
    bool changed = false;
    const char *p = (rest != NULL && *rest != 0) ? rest : "STATUS";
    while (p != NULL && *p != 0) {
        const char *next;
        float v = 0.0f;
        char host[HC_CFG_HOST_MAX];

        if ((next = kv(p, "HOST", host, sizeof host)) != NULL) {
            if (host[0] == 0) {
                err(o, "TLM HOST needs a dotted quad, e.g. HOST=192.168.1.20");
                return;
            }
            hc_copy_str(g_cfg.tlm_host, sizeof g_cfg.tlm_host, host);
            changed = true;
            p = next;
            continue;
        }
        if ((next = num_at(p, "PORT", &v)) != NULL) {
            if (v < 1.0f || v > 65535.0f) {
                err(o, "TLM PORT needs 1..65535");
                return;
            }
            g_cfg.tlm_port = (uint16_t)v;
            changed = true;
            p = next;
            continue;
        }
        if ((next = num_at(p, "RATE", &v)) != NULL) {
            if (v < 0.0f || v > 20.0f) {
                err(o, "TLM RATE needs 0..20 Hz (0 pauses the push, keeping the destination)");
                return;
            }
            g_cfg.tlm_rate_hz = (uint8_t)v;
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "ON")) != NULL) {
            g_cfg.tlm_enabled = true;
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "OFF")) != NULL) {
            g_cfg.tlm_enabled = false;
            changed = true;
            p = next;
            continue;
        }
        if (word(p, "STATUS") != NULL) {
            app(o, "TLM %s host='%s' port=%u rate=%u Hz  sent=%lu pkts / %lu bytes\r\n",
                g_cfg.tlm_enabled ? "on" : "off",
                g_cfg.tlm_host[0] ? g_cfg.tlm_host : "(no destination)",
                (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
                (unsigned long)hc_udp_tx_packets(), (unsigned long)hc_udp_tx_bytes());
            return;
        }
        err(o, "unknown TLM argument (HOST= PORT= RATE= ON OFF STATUS)");
        return;
    }
    if (changed) {
        hc_cfg_sanitize();
        hc_cfg_save();                 /* the laptop's IP is boring to type twice, and
                                        * nothing about storing it is unsafe */
        hc_udp_notify_config_changed();
        ok(o, "telemetry updated");
        app(o, "TLM %s host='%s' port=%u rate=%u Hz\r\n", g_cfg.tlm_enabled ? "on" : "off",
            g_cfg.tlm_host[0] ? g_cfg.tlm_host : "(no destination)",
            (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz);
        if (g_cfg.tlm_enabled && !hc_wifi_connected()) {
            app(o, "   note: Wi-Fi is not up yet, so nothing is on the wire (NET shows why)\r\n");
        }
    }
}

/* ------------------------------------------------------------- Wi-Fi role */
static const char *mode_name(int m)
{
    return (m == HC_WIFI_STA) ? "STA" : (m == HC_WIFI_AP) ? "AP" : "OFF";
}

/* Where the telemetry push would actually go. An explicit host wins; with AP
 * role and no host configured the target is the one laptop that joined us, so
 * "join the AP, run udp_tool.py listen" is the whole bench setup. */
static const char *tlm_target_str(void)
{
    static char buf[HC_CFG_HOST_MAX + 24];
    if (g_cfg.tlm_host[0] != '\0') {
        snprintf(buf, sizeof buf, "%s", g_cfg.tlm_host);
    } else if (hc_wifi_mode() == HC_WIFI_AP) {
        char ip[16];
        if (hc_wifi_first_client(ip, sizeof ip)) {
            snprintf(buf, sizeof buf, "%s(auto)", ip);
        } else {
            snprintf(buf, sizeof buf, "(auto: nobody on our AP)");
        }
    } else {
        snprintf(buf, sizeof buf, "(no destination)");
    }
    return buf;
}

/* What was asked for and what the radio really did are printed apart: a wrong
 * passphrase, a 5 GHz-only SSID (the S3 has no 5 GHz radio) and a dead AP would
 * otherwise all look identical from here. */
static void wifi_report(out_t *o, const char *prefix)
{
    hc_wifi_stat_t w;
    hc_wifi_status(&w);
    app(o, "%s role=%s running=%s ip=%s mask=%s gw=%s mac=%s ch=%d rssi=%d ap_clients=%d%s\r\n",
        prefix, mode_name(hc_cfg_wifi_role()), mode_name(w.mode),
        w.ip, w.mask, w.gw, w.mac, w.channel, w.rssi, w.ap_clients,
        /* 'silenced' is not 'role OFF': the network is still configured and comes
         * back after a reboot. Say so, or this line reads like a lost config. */
        g_cfg.wifi_silenced ? "   <- silenced this boot ('WIFI OFF'): the configured role is "
                             "still stored, 'WIFI ON' restores it" : "");
#ifdef CONFIG_HC_ENABLE_WIFI
    if (w.mode == HC_WIFI_AP) {
        app(o, "     join '%s' (%s) and open http://%s:%u/  - commands to udp/%u\r\n",
            g_cfg.ap_ssid[0] ? g_cfg.ap_ssid : CONFIG_HC_AP_SSID,
            g_cfg.ap_pass[0] ? "WPA2" : "OPEN", w.ip, (unsigned)g_cfg.web_port,
            (unsigned)g_cfg.cmd_port);
        /* Naming the joined stations is what makes the hotspot usable: the PC has
         * an address out of our DHCP pool and nothing else to look it up with. */
        hc_wifi_client_t cl[4];
        const int n = hc_wifi_client_list(cl, (int)(sizeof cl / sizeof cl[0]));
        if (n <= 0) {
            app(o, "     nobody has joined yet%s\r\n",
                g_cfg.tlm_host[0] ? "" : "  (no TLM HOST= set: the push follows the "
                                   "first station that joins)");
        } else {
            for (int i = 0; i < n; i++) {
                app(o, "     station %d: %s  %s  %d dBm\r\n", i + 1, cl[i].ip,
                    cl[i].mac, cl[i].rssi);
            }
        }
    }
    if (w.mode == HC_WIFI_STA && !w.sta_up) {
        app(o, "     station not up: WIFI MODE=STA SSID=name PASS=secret, and the AP "
               "must be 2.4 GHz (ESP32-S3 cannot see 5 GHz)\r\n");
    }
#else
    app(o, "     CONFIG_HC_ENABLE_WIFI=n in this build: no radio, nothing to reach\r\n");
#endif
}

static void cmd_ip(out_t *o)
{
    wifi_report(o, "IP");
}

/* Role and credentials are runtime state: reflashing to change an SSID is not
 * acceptable once the box is up a mast. Everything is stored in NVS first, then
 * applied to the driver in place. */
static void cmd_wifi(out_t *o, const char *rest)
{
    bool changed = false;
    bool ask_save = false;
    bool silenced = false;
    int want = -1;
    const char *p = (rest != NULL && *rest != 0) ? rest : "STATUS";

    while (p != NULL && *p != 0) {
        const char *next;
        char val[HC_CFG_PASS_MAX];
        float v = 0.0f;

        if ((next = kv(p, "SSID", val, sizeof val)) != NULL) {
            hc_copy_str(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, val);
            changed = true;
            p = next;
            continue;
        }
        if ((next = kv(p, "PASS", val, sizeof val)) != NULL) {
            hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, val);
            changed = true;
            p = next;
            continue;
        }
        if ((next = kv(p, "SIP", val, sizeof val)) != NULL) {
            hc_copy_str(g_cfg.static_ip, sizeof g_cfg.static_ip, val);
            changed = true;
            p = next;
            continue;
        }
        if ((next = kv(p, "APSSID", val, sizeof val)) != NULL) {
            hc_copy_str(g_cfg.ap_ssid, sizeof g_cfg.ap_ssid, val);
            changed = true;
            p = next;
            continue;
        }
        if ((next = kv(p, "APPASS", val, sizeof val)) != NULL) {
            if (val[0] != '\0' && strlen(val) < 8u) {
                err(o, "APPASS must be empty (open AP, bench only) or >= 8 characters");
                return;
            }
            hc_copy_str(g_cfg.ap_pass, sizeof g_cfg.ap_pass, val);
            changed = true;
            p = next;
            continue;
        }
        if ((next = num_at(p, "APCH", &v)) != NULL) {
            g_cfg.ap_channel = (uint8_t)v;
            changed = true;
            p = next;
            continue;
        }
        if ((next = num_at(p, "TXP", &v)) != NULL) {
            if (v != 0.0f && (v < 8.0f || v > 84.0f)) {
                err(o, "WIFI TXP is in 0.25 dBm steps: 8..84 (2..21 dBm), 0 = driver default");
                return;
            }
            g_cfg.max_tx_power = (uint8_t)v;
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "SAVE")) != NULL) {
            ask_save = true;            /* make an OFF stick across reboots */
            p = next;
            continue;
        }
        if ((next = kv(p, "MODE", val, sizeof val)) != NULL) {
            if (strcasecmp(val, "STA") == 0) {
                want = HC_WIFI_STA;
            } else if (strcasecmp(val, "AP") == 0) {
                want = HC_WIFI_AP;
            } else if (strcasecmp(val, "OFF") == 0) {
                want = HC_WIFI_OFF;
            } else {
                err(o, "WIFI MODE needs STA, AP or OFF");
                return;
            }
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "OFF")) != NULL) {
            want = HC_WIFI_OFF;
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "ON")) != NULL) {
            /* Bare ON means "use the radio": keep a previously chosen role, and
             * otherwise pick STA when an SSID is known, AP when it is not. It may
             * NOT overrule an explicit MODE= earlier in the same line: 'WIFI
             * MODE=AP ... ON' is the natural way to write it, and taking the role
             * from the still-unapplied g_cfg.wifi_mode here put the box back into
             * STA while reporting success (found on the bench, not in the host
             * test, which started from OFF and so never noticed the clobber). */
            if (want < 0) {
                want = (g_cfg.wifi_mode != HC_WIFI_OFF) ? (int)g_cfg.wifi_mode
                       : (g_cfg.wifi_ssid[0] != '\0' ? HC_WIFI_STA : HC_WIFI_AP);
            }
            g_cfg.wifi_silenced = false;   /* un-silence as well as pick a role */
            changed = true;
            p = next;
            continue;
        }
        if (word(p, "RECONNECT") != NULL) {
            hc_wifi_apply_config();
            ok(o, "re-applying the stored configuration (IP shows what happened)");
            return;
        }
        if (word(p, "STATUS") != NULL) {
            wifi_report(o, "WIFI");
            return;
        }
        err(o, "unknown WIFI argument (MODE=STA|AP|OFF SSID= PASS= SIP= APSSID= APPASS= "
               "APCH= ON OFF [SAVE] RECONNECT STATUS)");
        return;
    }

    if (!changed) {
        wifi_report(o, "WIFI");
        return;
    }

    /* OFF without SAVE is a bench/RF-clean request for THIS boot only. Silencing
     * the radio must not delete the network the device was configured for: the
     * power guard, a carrier-phase run that wants a quiet spectrum, or a 'WIFI OFF'
     * typed to stop a brown-out loop all used to leave the box unreachable over IP
     * after the next reboot, because OFF was stored like any other role. */
    if (want == HC_WIFI_OFF && !ask_save) {
        silenced = true;
        g_cfg.wifi_silenced = true;
    } else if (want >= 0) {
        g_cfg.wifi_mode = (uint8_t)want;
        g_cfg.wifi_silenced = false;
    }
    hc_cfg_sanitize();
    if (silenced) {
        /* Keep the credentials and the role in NVS untouched. */
    } else {
        hc_cfg_save();                  /* role, SSID and AP settings survive a reboot */
    }
#ifdef CONFIG_HC_ENABLE_WIFI
    const esp_err_t e = hc_wifi_set_mode(hc_cfg_wifi_role());
    if (e != ESP_OK) {
        /* Usually STA role with no SSID, or the driver rejecting a channel. */
        app(o, "ERR radio did not start: %s (role=%s)\r\n",
            esp_err_to_name(e), mode_name((int)g_cfg.wifi_mode));
        app(o, "     settings are stored anyway; WIFI STATUS shows the live state\r\n");
        return;
    }
    if (silenced) {
        app(o, "OK radio silenced for THIS boot; configured role stays %s and is still in NVS - "
               "a reboot brings the network back. 'WIFI ON' now, or 'WIFI OFF SAVE' to make it stick\r\n",
            mode_name((int)g_cfg.wifi_mode));
    } else {
        app(o, "OK role set to %s - no reboot needed, persisted to NVS\r\n",
            mode_name((int)g_cfg.wifi_mode));
    }
    /* The IP services hang off the radio. Arming the radio has to arm them too:
     * a device that booted with the role OFF (power guard, or a board whose
     * credentials were only just typed in) otherwise gets a station link with no
     * Web server, and 'web=down port=80' then reads like a broken server instead
     * of one that was never started. Going back to OFF closes the port. */
    if (hc_cfg_wifi_role() != HC_WIFI_OFF) {
        if (g_cfg.web_enabled && !hc_web_running() && hc_web_start() == ESP_OK) {
            app(o, "     web server started on port %u\r\n", (unsigned)g_cfg.web_port);
        }
    } else if (hc_web_running()) {
        hc_web_stop();
        app(o, "     web server stopped\r\n");
    }
    wifi_report(o, "     ");
#else
    app(o, "OK role stored (%s), but this build has CONFIG_HC_ENABLE_WIFI=n - there is no "
           "radio to use it\r\n", mode_name((int)g_cfg.wifi_mode));
#endif
}

/* ------------------------------------------------------------------- verbs */
static void cmd_help(out_t *o)
{
    app(o, "HC command protocol v1 (see firmware/PROTOCOL.md)\r\n"
           "  HELP ID STAT CFG SV [ant] IMU SENS NET WS [HZ=n] LOG [CLEAR]\r\n"
           "  SET <K>=<V>   K: L(mm) HOF MYAW MRR MRP DEC (deg) UDPH UDPP UDPR WEBP CMDP\r\n"
           "               TXP SSID SIP APSSID APCH BAUD0183 (see GET for the full list)\r\n"
           "               CMDP TXP SSID SIP WPASS APSSID APCH APPASS\r\n"
           "  GET <K> (same keys, secrets read back as set) | SAVE | FACTORYRESET\r\n"
           "  REBOOT\r\n"
           "  CAL START | STOP | STATUS | REC ON|OFF | LOAD OFF=x,y,z SC=a,b,c FIELD=n\r\n"
           "  MAGSNAP                          (one $HCMAG raw-sample line)\r\n"
           "  REINIT SENS | GNSS | ALL               (re-probe I2C / re-arm the rawx stream)\r\n"
           "  GNSS RECOVER | RESET | STATUS          (re-send init / pulse RESET_N on GPIO15 / gate info)\r\n"
           "  TLM [HOST=ip PORT=n RATE=hz ON OFF STATUS]\r\n"
           "  WIFI [MODE=STA|AP|OFF SSID=x PASS=y SIP=ip APSSID=x APPASS=y APCH=n TXP=n]\r\n"
           "       [ON OFF RECONNECT STATUS]   AP role = the device makes its own net\r\n"
           "  IP                               (address / mask / gw / MAC / RSSI)\r\n"
           "  HDSEND [ANT=1|2|ALL] CLS=hh ID=hh [PAY=hexhex]   raw protocol frame + ACK\r\n"
           "  HDSEND LIST                      (known class/id and what to try)\r\n"
           "  RAWLOG ON|OFF|READ|STATUS               (Codex raw UART capture)\r\n"
           "  LOG LEVEL=<none|error|warn|info|debug|verbose>\r\n"
           "  NAME [text] [HOST=label]          (who am I on a multi-device net)\r\n");
}

/* ------------------------------------------------------------------ HDSEND */
/* The module's configuration surface is undocumented and firmware-specific: whether a
 * position/velocity solution, NMEA GGA, or another message can be switched on at all is
 * only knowable by asking and reading ACK-OK / ACK-NAK. Rather than recompile per
 * attempt, expose the raw frame: HDSEND CLS=06 ID=01 PAY=0E0001 */
static int hexbytes(const char *s, uint8_t *out, int cap)
{
    int n = 0;
    while (s && *s) {
        int v = 0;
        for (int i = 0; i < 2; i++) {
            const char c = *s++;
            if (c >= '0' && c <= '9') {
                v = v * 16 + (c - '0');
            } else if (c >= 'a' && c <= 'f') {
                v = v * 16 + (c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                v = v * 16 + (c - 'A' + 10);
            } else {
                return -1;                  /* odd length or non-hex */
            }
        }
        if (n >= cap) {
            return -1;
        }
        out[n++] = (uint8_t)v;
    }
    return n;
}

static void cmd_hdsend(out_t *o, const char *p)
{
    /* A probe command gets typed by hand under pressure, so its keys may come in any
     * order (unlike TLM/WIFI, whose grammar is positional and documented). */
    char sb[128];
    snprintf(sb, sizeof sb, "%s", p ? p : "");

    bool want_list = false;
    int want = -1;                       /* -1 = both antennas */
    int cls = -1, id = -1, npay = 0;
    uint8_t pay[24];

    for (char *tk = strtok(sb, " \t"); tk; tk = strtok(NULL, " \t")) {
        char *eq = strchr(tk, '=');
        if (!eq) {
            if (strcasecmp(tk, "LIST") == 0) {
                want_list = true;
            }
            continue;
        }
        *eq = '\0';
        const char *val = eq + 1;
        if (strcasecmp(tk, "ANT") == 0) {
            want = (strcasecmp(val, "ALL") == 0) ? -1 : ((atoi(val) == 2) ? 1 : 0);
        } else if (strcasecmp(tk, "CLS") == 0) {
            cls = (int)strtol(val, NULL, 16);
        } else if (strcasecmp(tk, "ID") == 0) {
            id = (int)strtol(val, NULL, 16);
        } else if (strcasecmp(tk, "PAY") == 0) {
            npay = hexbytes(val, pay, (int)sizeof pay);
            if (npay < 0) {
                err(o, "HDSEND PAY must be an even number of hex digits");
                return;
            }
        } else {
            char m[64];
            snprintf(m, sizeof m, "HDSEND: unknown key '%.16s'", tk);
            err(o, m);
            return;
        }
    }

    if (want_list) {
        app(o, "HDSEND class/id as documented for this protocol (SPEC \u00a73.2):\r\n");
        app(o, "  %02X %02X  NAV-SVINFO   pseudorange + look angles\r\n", HD_CLS_NAV, HD_ID_NAV_SVINFO);
        app(o, "  %02X %02X  RXM-RAWX     raw carrier phase\r\n", HD_CLS_RXM, HD_ID_RXM_RAWX);
        app(o, "  %02X %02X  CFG-MSG      PAY=<msgClass><msgId><on>  enables a message\r\n", HD_CLS_CFG, HD_ID_CFG_MSG);
        app(o, "  %02X %02X  MON-VER      firmware version\r\n", HD_CLS_MON, HD_ID_MON_VER);
        app(o, "HDSEND measured on this bench (HD8040D, fw 3.1509.dcaae6):\r\n");
        app(o, "  it streams 01/01, 01/02 (POSLLH = its own lat/lon), 01/11, 01/12, 01/21,\r\n");
        app(o, "  01/22, 01/30 (SVINFO), 01/31, 02/57 (RAWX) and 0A/04 without being asked.\r\n");
        app(o, "  class-02 config frames are answered with ACK-OK; most class-06 (u-blox style)\r\n");
        app(o, "  enables are NAKed, every attempt to switch NMEA output on (0E xx) included.\r\n");
        app(o, "  That is why the 0183 port's latitude/longitude is built from binary POSLLH.\r\n");
        app(o, "HDSEND then watch 'STAT msg a1:' - it lists every class/id the module\r\n");
        app(o, "  actually sends, and the log dumps the payload of each new one in hex.\r\n");
        return;
    }

    if (cls < 0 || id < 0 || cls > 0xFF || id > 0xFF) {
        err(o, "HDSEND needs CLS=hh ID=hh [PAY=hexhex] [ANT=1|2|ALL]");
        return;
    }

    for (int a = 0; a < 2; a++) {
        if (want >= 0 && want != a) {
            continue;
        }
        uint32_t ok0 = 0, nak0 = 0;
        hc_gnss_ack_counters(a, &ok0, &nak0);
        const esp_err_t e = hc_gnss_send_raw(a, (uint8_t)cls, (uint8_t)id, pay, (size_t)npay);
        if (e != ESP_OK) {
            app(o, "HDSEND ANT%d: send failed (%s)\r\n", a + 1, esp_err_to_name(e));
            continue;
        }
        bool nak = false;
        uint8_t acls = 0, aid = 0;
        if (hc_gnss_wait_ack(a, ok0, nak0, 800, &nak, &acls, &aid)) {
            app(o, "HDSEND ANT%d -> %s for %02X %02X\r\n", a + 1,
                nak ? "ACK-NAK (module rejected it)" : "ACK-OK (accepted)", acls, aid);
        } else {
            app(o, "HDSEND ANT%d -> no ACK in 800 ms (not a config frame, or silent)\r\n", a + 1);
        }
    }
    app(o, "HDSEND watch 'STAT msg a1:' and the log's 'msg NN NN len=' dumps\r\n");
}

/* ------------------------------------------------------------------ dispatch */
int hc_cmd_exec(const char *line, char *out, size_t cap)
{
    out_t o = { out, 0, cap, false };
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';

    char buf[384];
    snprintf(buf, sizeof buf, "%s", line ? line : "");
    char *s = ltrim(buf);
    /* strip a trailing CR/LF and an optional NMEA-style trailer */
    char *nl = strpbrk(s, "\r\n");
    if (nl) {
        *nl = '\0';
    }

    const char *rest;

    if (!*s) {
        err(&o, "empty command");
        return (int)o.n;
    }

    if ((rest = word(s, "HELP"))) {
        cmd_help(&o);
    } else if ((rest = word(s, "ID"))) {
        (void)rest;
        app(&o, "ID %s\r\n", hc_cmd_version_string());
        app(&o, "ID board ESP32-S3-WROOM-1-N16R8  baseline=%.3f m  N2K SA=%u\r\n",
            (double)g_cfg.baseline_m, (unsigned)g_cfg.n2k_src_addr);
        app(&o, "ID reset cause=%d  heap internal=%u\r\n",
            (int)esp_reset_reason(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        {
            char ota_desc[96] = "";
            hc_ota_report(ota_desc, sizeof ota_desc);
            app(&o, "ID %s\r\n", ota_desc);
        }
    } else if ((rest = word(s, "STAT")) || (rest = word(s, "STATUS"))) {
        (void)rest;
        cmd_stat(&o);
    } else if ((rest = word(s, "CFG")) || (rest = word(s, "GETCFG"))) {
        (void)rest;
        cmd_cfg(&o);
    } else if ((rest = word(s, "SV")) || (rest = word(s, "SAT"))) {
        int ant = 0;
        if (rest && *rest) {
            const char *a = word(rest, "ANT");
            if (a) {
                ant = atoi(a);
            } else {
                ant = atoi(rest);
            }
            if (ant < 0 || ant > 1) {
                ant = 0;
            }
        }
        cmd_sv(&o, ant);
    } else if ((rest = word(s, "IMU"))) {
        (void)rest;
        cmd_imu(&o);
    } else if ((rest = word(s, "SENS"))) {
        (void)rest;
        const hc_sensor_stat_t *s = hc_sensors_status();
        app(&o, "SENS imu=%s @0x%02X  mag=%s @0x%02X  bno085=%s  I2C %d kHz\r\n",
            s->whoami_txt, s->imu_addr, s->mag_present ? "MMC5983MA" : "none",
            s->mag_addr, s->bno085_present ? "yes" : "no", CONFIG_HC_I2C_KHZ);
        app(&o, "SENS read errors imu=%lu mag=%lu  set/reset=%lu\r\n",
            (unsigned long)s->n_imu_read_err, (unsigned long)s->n_mag_read_err,
            (unsigned long)s->n_setreset);
    } else if ((rest = word(s, "IP"))) {
        (void)rest;
        cmd_ip(&o);
    } else if ((rest = word(s, "LOG"))) {
        /* Read the device's own log ring over any transport. This plus the
         * Web panel is what replaces the USB serial monitor. */
        if (rest && word(rest, "CLEAR")) {
            hc_log_capture_clear();
            app(&o, "OK log ring cleared (seq stays %lu)\r\n",
                (unsigned long)hc_log_seq());
        } else {
            char *tmp = malloc(1600);
            if (!tmp) {
                err(&o, "no memory for log tail");
            } else {
                uint32_t next = 0;
                const size_t n = hc_log_tail(0, tmp, 1600, &next);
                app(&o, "LOG seq=%lu dropped=%lu last %u bytes (LOG CLEAR to empty)\r\n",
                    (unsigned long)next, (unsigned long)hc_log_dropped(), (unsigned)n);
                app(&o, "%s", tmp);
                free(tmp);
            }
            (void)rest;
        }
    } else if ((rest = word(s, "WS"))) {
        /* WebSocket status-push rate for the Web page. Same interpreter, so it
         * works over the serial console and UDP too, not just the dropdown. */
        int hz = -1;
        float x = 0.0f;
        if (rest && num_at(rest, "HZ", &x)) {
            hz = (int)(x + 0.5f);
        } else if (rest && *rest && parse_num(rest, &x)) {
            hz = (int)(x + 0.5f);        /* bare 'WS 5' also accepted */
        }
        if (hz < 0) {
            app(&o, "WS web=%s push=%d Hz (WS HZ=1|2|5|10|20)\r\n",
                hc_web_running() ? "up" : "down", hc_web_push_hz());
        } else {
            hc_web_set_push_hz(hz);
            g_cfg.ws_push_hz = (uint8_t)hc_web_push_hz();
            hc_cfg_save();
            app(&o, "OK web ws push now %d Hz%s (stored)\r\n", hc_web_push_hz(),
                hz > 50 ? " (clamped to 50)" : (hz == 0 ? " (push off, page polls)" : ""));
        }
    } else if ((rest = word(s, "RAWLOG"))) {
        /* Codex 2026-12-05: bounded polling, disabled after reboot/inactivity. */
        return hc_capture_command(rest, out, cap);
    } else if ((rest = word(s, "HDSEND"))) {
        cmd_hdsend(&o, rest);
    } else if ((rest = word(s, "NET"))) {
        (void)rest;
        wifi_report(&o, "NET");
        app(&o, "NET web=%s port=%u  cmd port=%u  tlm -> %s:%u @%u Hz (%s)\r\n",
            hc_web_running() ? "up" : "down", (unsigned)g_cfg.web_port,
            (unsigned)g_cfg.cmd_port, tlm_target_str(), (unsigned)g_cfg.tlm_port,
            (unsigned)g_cfg.tlm_rate_hz, g_cfg.tlm_enabled ? "on" : "off");
#if !CONFIG_HC_ENABLE_WIFI
        app(&o, "NET this build has CONFIG_HC_ENABLE_WIFI=n: the settings parse and "
                "store, but there is no radio in the image\r\n");
#endif
    } else if ((rest = word(s, "CAL"))) {
        const char *r2;
        if (!rest || !*rest) {
            rest = "STATUS";
        }
        if (word(rest, "START")) {
            if (g_cfg.cal_running) {
                ok(&o, "calibration already running");
            } else {
                hc_magcal_begin();
                ok(&o, "calibration started: rotate through all attitudes for >= 60 s, "
                       "then 'CAL STOP' (or long-press BOOT) to store");
            }
        } else if (word(rest, "STOP") || word(rest, "FINISH")) {
            if (!g_cfg.cal_running) {
                err(&o, "no calibration running");
            } else if (hc_magcal_finish()) {
                hc_cfg_save();
                ok(&o, "calibration stored to NVS");
            } else {
                err(&o, "calibration rejected: not enough attitude coverage "
                        "(rotate through roll/pitch/yaw and try again)");
            }
        } else if ((r2 = word(rest, "REC"))) {
            const bool on = word(r2, "ON") != NULL;
            hc_udp_mag_rec(on);
            if (on) {
                ok(&o, "raw $HCMAG samples now pushed every telemetry cycle - "
                       "run host_test/mag_record.py on the PC to archive them");
            } else {
                ok(&o, "mag recorder off");
            }
        } else if (word(rest, "LOAD")) {
            /* Offline-fit write-back: host mag_fit.py computes offset/scale (or
             * a full 3x3 soft-iron / axis-misalignment matrix) from an archived
             * rotation file; numbers are clamped to physical sanity so a typo
             * cannot poison the chain. MAT is optional and keeps SC for legacy
             * clients; if MAT is given SC may be omitted (diag is taken from it). */
            float off[3] = { 0 }, sc[3] = { 0 }, field = 0.0f;
            float mat[3][3] = {{ 0 }};
            char *q = strstr(rest, "OFF=");
            char *qs = strstr(rest, "SC=");
            char *qf = strstr(rest, "FIELD=");
            char *qm = strstr(rest, "MAT=");
            bool has_sc = qs != NULL, has_mat = qm != NULL;
            bool good = q && qf && (has_sc || has_mat);
            if (good) {
                good = (sscanf(q + 4, "%f,%f,%f", &off[0], &off[1], &off[2]) == 3 &&
                        sscanf(qf + 6, "%f", &field) == 1);
            }
            if (good && has_sc) {
                good = sscanf(qs + 3, "%f,%f,%f", &sc[0], &sc[1], &sc[2]) == 3;
            }
            if (good && has_mat) {
                good = sscanf(qm + 4,
                              "%f,%f,%f,%f,%f,%f,%f,%f,%f",
                              &mat[0][0], &mat[0][1], &mat[0][2],
                              &mat[1][0], &mat[1][1], &mat[1][2],
                              &mat[2][0], &mat[2][1], &mat[2][2]) == 9;
            }
            if (good) {
                for (int i = 0; i < 3 && good; i++) {
                    good = isfinite(off[i]) && fabsf(off[i]) < 200.0f;
                }
                if (has_sc) {
                    for (int i = 0; i < 3 && good; i++) {
                        good = isfinite(sc[i]) && sc[i] > 0.2f && sc[i] < 5.0f;
                    }
                }
                if (has_mat) {
                    for (int r = 0; r < 3 && good; r++) {
                        for (int c = 0; c < 3 && good; c++) {
                            good = isfinite(mat[r][c]) && fabsf(mat[r][c]) < 5.0f;
                        }
                    }
                    /* Reject singular/mirror transforms: a soft-iron map is an
                     * invertible positive-orientation matrix with sane scale. */
                    if (good) {
                        const float det =
                            mat[0][0] * (mat[1][1] * mat[2][2] - mat[1][2] * mat[2][1]) -
                            mat[0][1] * (mat[1][0] * mat[2][2] - mat[1][2] * mat[2][0]) +
                            mat[0][2] * (mat[1][0] * mat[2][1] - mat[1][1] * mat[2][0]);
                        good = isfinite(det) && det > 0.05f && det < 125.0f;
                    }
                }
                good = good && isfinite(field) && field > 5.0f && field < 120.0f;
            }
            if (!good) {
                err(&o, "CAL LOAD needs OFF=x,y,z FIELD=n and SC=a,b,c or MAT=9 values "
                       "(|off|<200, 0.2<sc<5, det>0, 5<FIELD<120)");
            } else {
                for (int i = 0; i < 3; i++) {
                    g_cfg.mag_offset[i] = off[i];
                }
                if (has_mat) {
                    memcpy(g_cfg.mag_mat, mat, sizeof mat);
                    for (int i = 0; i < 3; i++) {
                        g_cfg.mag_scale[i] = mat[i][i];
                    }
                } else {
                    memset(g_cfg.mag_mat, 0, sizeof g_cfg.mag_mat);
                    for (int i = 0; i < 3; i++) {
                        g_cfg.mag_mat[i][i] = sc[i];
                        g_cfg.mag_scale[i]  = sc[i];
                    }
                }
                g_cfg.mag_mat_set = true;
                g_cfg.mag_field_nominal_uT = field;
                g_cfg.mag_calibrated = true;
                hc_cfg_save();
                ok(&o, "offline calibration loaded and stored to NVS");
            }
        } else if (word(rest, "STATUS")) {
            app(&o, "CAL %s rec=%s n=%lu calibrated=%s offsets=(%.1f, %.1f, %.1f) scales=(%.3f, %.3f, %.3f)\r\n",
                g_cfg.cal_running ? "RUNNING" : "idle",
                hc_udp_mag_rec_on() ? "on" : "off", (unsigned long)g_cfg.cal_n,
                g_cfg.mag_calibrated ? "yes" : "no",
                (double)g_cfg.mag_offset[0], (double)g_cfg.mag_offset[1], (double)g_cfg.mag_offset[2],
                (double)g_cfg.mag_scale[0], (double)g_cfg.mag_scale[1], (double)g_cfg.mag_scale[2]);
            app(&o, "CAL MAT=(%.4f,%.4f,%.4f;%.4f,%.4f,%.4f;%.4f,%.4f,%.4f) field=%.1f uT %s\r\n",
                (double)g_cfg.mag_mat[0][0], (double)g_cfg.mag_mat[0][1], (double)g_cfg.mag_mat[0][2],
                (double)g_cfg.mag_mat[1][0], (double)g_cfg.mag_mat[1][1], (double)g_cfg.mag_mat[1][2],
                (double)g_cfg.mag_mat[2][0], (double)g_cfg.mag_mat[2][1], (double)g_cfg.mag_mat[2][2],
                (double)g_cfg.mag_field_nominal_uT,
                g_cfg.mag_mat_set ? "full" : "legacy");
        } else {
            err(&o, "CAL needs START | STOP | STATUS");
        }
    } else if ((rest = word(s, "MAGSNAP"))) {
        (void)rest;
        const hc_sensor_stat_t *s2 = hc_sensors_status();
        char line[96];
        const int n = hc_tlm_build_mag(hc_udp_cmd_count(), esp_timer_get_time(),
                                       s2->mag_last, line, sizeof line);
        if (n > 0) {
            app(&o, "%s", line);
        } else {
            err(&o, "snapshot failed");
        }
    } else if ((rest = word(s, "GNSS"))) {
        if (!rest || !*rest || word(rest, "RECOVER") || word(rest, "REINIT")) {
            /* Re-send the volatile LC29H init commands (PQTMVERNO, PQTMTAR
             * enable, GGA/GSV/RMC rates) without trying an unverified reset
             * command. Used manually or by the automatic 30 s recovery. */
            for (int a = 0; a < 2; a++) {
                hc_gnss_enable_stream(a, true);
            }
            ok(&o, "GNSS recover: init commands re-sent (TAR/NMEA enable)");
        } else if (word(rest, "RESET")) {
            const esp_err_t e = hc_gnss_hw_reset();
            if (e == ESP_OK) {
                for (int a = 0; a < 2; a++) {
                    hc_gnss_enable_stream(a, true);
                }
                ok(&o, "GNSS hardware reset pulsed (GPIO15) + init commands re-sent");
            } else {
                err(&o, "GNSS hardware reset not available (check CONFIG_HC_GNSS_RST_GPIO)");
            }
        } else if (word(rest, "STATUS")) {
            hc_solver_diag_t d = hc_solver_diag();
            app(&o, "GNSS source quality=%d  fixed_gate=%d  acc_ok=%d  bl_ok=%d  score=%.0f  "
                    "bl=%.3f m  acc=%.2f deg  innov=%.2f deg  reject=%d  gate=%s\r\n",
                d.ext_quality, d.gnss_fixed ? 1 : 0, d.gnss_acc_ok ? 1 : 0,
                d.gnss_bl_ok ? 1 : 0, (double)d.gnss_score,
                (double)d.ext_baseline_m, (double)d.ext_acc_deg,
                (double)d.gnss_innov_deg, d.gnss_reject,
                d.gnss_gate[0] ? d.gnss_gate : "ok");
        } else {
            err(&o, "GNSS needs RECOVER | STATUS");
        }
    } else if ((rest = word(s, "REINIT")) || (rest = word(s, "RESET"))) {
        /* A bare REINIT means "everything": on the bench that is what people mean
         * when they type it, and both operations are safe (no heading is
         * republished by either). */
        const bool all = (!rest || !*rest || word(rest, "ALL") != NULL);
        const bool sens = all || (rest && word(rest, "SENS") != NULL);
        const bool gnss = all || (rest && word(rest, "GNSS") != NULL);
        bool did = false;
        if (sens) {
            hc_sensor_stat_t fresh;
            const esp_err_t e = hc_sensors_init(&fresh);
            app(&o, "REINIT SENS %s (%s)\r\n", e == ESP_OK ? "ok" : "FAILED", esp_err_to_name(e));
            did = true;
        }
        if (gnss) {
            for (int a = 0; a < 2; a++) {
                hc_gnss_enable_stream(a, false);
                vTaskDelay(pdMS_TO_TICKS(120));
                hc_gnss_enable_stream(a, true);
            }
            app(&o, "REINIT GNSS ok (rawx + SVINFO streams re-armed)\r\n");
            did = true;
        }
        if (!did) {
            err(&o, "REINIT needs SENS | GNSS | ALL");
        } else {
            ok(&o, "re-initialised");
        }
    } else if ((rest = word(s, "TLM")) || (rest = word(s, "TELEM"))) {
        cmd_tlm(&o, rest);
    } else if ((rest = word(s, "WIFI")) || (rest = word(s, "LAN"))) {
        cmd_wifi(&o, rest);
    } else if ((rest = word(s, "SET"))) {
        if (!rest || !*rest) {
            err(&o, "SET needs KEY=VALUE (CFG lists the keys)");
            return (int)o.n;
        }
        char *kv = ltrim((char *)rest);
        char *eq = strchr(kv, '=');
        if (!eq) {
            err(&o, "SET needs KEY=VALUE");
            return (int)o.n;
        }
        *eq = '\0';
        const char *key = kv;
        char *val = ltrim(eq + 1);
        char vbuf[64];
        snprintf(vbuf, sizeof vbuf, "%s", val);
        char *vend = vbuf;
        while (*vend && !isspace((unsigned char)*vend)) {
            vend++;
        }
        *vend = '\0';

        /* string parameters first (they are not in the numeric table) */
        if (strcasecmp(key, "SSID") == 0 || strcasecmp(key, "WPASS") == 0 ||
            strcasecmp(key, "SIP") == 0 || strcasecmp(key, "APSSID") == 0 ||
            strcasecmp(key, "APPASS") == 0 || strcasecmp(key, "APCH") == 0 ||
            strcasecmp(key, "UDPH") == 0 || strcasecmp(key, "NAME") == 0 ||
            strcasecmp(key, "HOST") == 0) {
            if (strcasecmp(key, "NAME") == 0) {
                hc_copy_str(g_cfg.dev_name, sizeof g_cfg.dev_name, vbuf);
            } else if (strcasecmp(key, "HOST") == 0) {
                if (vbuf[0] != '\0' && strcasecmp(vbuf, "AUTO") != 0) {
                    hc_copy_str(g_cfg.mdns_host, sizeof g_cfg.mdns_host, vbuf);
                } else {
                    g_cfg.mdns_host[0] = '\0';
                }
            } else if (strcasecmp(key, "SSID") == 0) {
                hc_copy_str(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, vbuf);
            } else if (strcasecmp(key, "WPASS") == 0) {
                hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, vbuf);
            } else if (strcasecmp(key, "SIP") == 0) {
                hc_copy_str(g_cfg.static_ip, sizeof g_cfg.static_ip, vbuf);
            } else if (strcasecmp(key, "APSSID") == 0) {
                hc_copy_str(g_cfg.ap_ssid, sizeof g_cfg.ap_ssid, vbuf);
            } else if (strcasecmp(key, "UDPH") == 0) {
                hc_copy_str(g_cfg.tlm_host, sizeof g_cfg.tlm_host, vbuf);
            } else if (strcasecmp(key, "APPASS") == 0) {
                if (vbuf[0] != '\0' && strlen(vbuf) < 8u) {
                    err(&o, "SET APPASS must be empty (open AP) or >= 8 characters");
                    return (int)o.n;
                }
                hc_copy_str(g_cfg.ap_pass, sizeof g_cfg.ap_pass, vbuf);
            } else {
                float f = 0.0f;
                if (!parse_num(vbuf, &f)) {
                    err(&o, "SET APCH needs a channel number 1-13");
                    return (int)o.n;
                }
                if (f < 1.0f || f > 13.0f) {
                    err(&o, "SET APCH out of range (1..13)");
                    return (int)o.n;
                }
                g_cfg.ap_channel = (uint8_t)f;
            }
            hc_cfg_sanitize();
            hc_cfg_save();
            hc_udp_notify_config_changed();
            /* No reboot: the driver is re-configured in place. A role change goes
             * through 'WIFI MODE=...', which reports why the radio did not come
             * up; storing an SSID by itself never kills the link. */
            hc_wifi_apply_config();
            app(&o, "OK %s stored and applied (role=%s - WIFI MODE=STA|AP|OFF to switch)\r\n",
                key, mode_name(hc_cfg_wifi_role()));
            return (int)o.n;
        }

        /* Numeric network parameters. The rate and the TX power are applied
         * immediately; a port cannot be re-bound under a running socket, so the
         * reply says when it lands. Everything still goes through sanitize, so
         * 'SET CMDP=80' cannot silently collide with the Web server. */
        int nk = -1;
        if      (strcasecmp(key, "UDPP") == 0) { nk = 0; }
        else if (strcasecmp(key, "UDPR") == 0) { nk = 1; }
        else if (strcasecmp(key, "WEBP") == 0) { nk = 2; }
        else if (strcasecmp(key, "CMDP") == 0) { nk = 3; }
        else if (strcasecmp(key, "TXP")  == 0) { nk = 4; }
        else if (strcasecmp(key, "BAUD0183") == 0) { nk = 5; }
        if (nk >= 0) {
            float v = 0.0f;
            if (!parse_num(vbuf, &v)) {
                err(&o, "value must be a number");
                return (int)o.n;
            }
            float lo = 1.0f, hi = 65535.0f;
            const char *what = "port";
            bool live = false;
            switch (nk) {
            case 0: what = "telemetry port";                      break;
            case 1: what = "telemetry rate"; lo = 1; hi = 20;     live = true; break;
            case 2: what = "web port";                           break;
            case 3: what = "command port";                       break;
            case 4: what = "max TX power";   lo = 0; hi = 84;     live = true; break;
            /* The 0183 line rate is worth a key: 4800 baud carries about 480 B/s and
             * the sentence set (HDT/HDM/ROT at the HDT rate plus GGA) is already
             * close to that, so a STAT reply queues for seconds. Shipping default
             * stays 4800 (marine standard - that is what a plotter expects on the
             * wire); the bench runs the maximum, 115200, so the line is never the
             * thing under test. Applied in place with uart_setattr(): no reboot. */
            case 5: what = "0183 baud";      lo = 1200; hi = 115200; live = true; break;
            }
            if (v < lo || v > hi) {
                char m[64];
                snprintf(m, sizeof m, "%s out of range (%.0f..%.0f)", what,
                         (double)lo, (double)hi);
                err(&o, m);
                return (int)o.n;
            }
            switch (nk) {
            case 0: g_cfg.tlm_port     = (uint16_t)v; break;
            case 1: g_cfg.tlm_rate_hz  = (uint8_t)v;  break;
            case 2: g_cfg.web_port     = (uint16_t)v; break;
            case 3: g_cfg.cmd_port     = (uint16_t)v; break;
            case 4: g_cfg.max_tx_power = (uint8_t)v;  break;
            case 5: g_cfg.nmea0183_baud = (uint32_t)v; break;   /* not uint16_t! */
            }
            hc_cfg_sanitize();
            hc_cfg_save();
            if (nk == 4) {
                hc_wifi_apply_config();
            } else if (nk == 5) {
                const esp_err_t e = hc_nmea0183_set_baud((uint32_t)v);
                if (e == ESP_OK) {
                    app(&o, "OK 0183 baud = %s applied on the fly, no reboot "
                           "(line now running at %lu bit/s)\r\n",
                        vbuf, (unsigned long)hc_nmea0183_baud());
                } else {
                    /* Nothing to re-time: the 0183 output is disabled in this build.
                     * The stored value is still right and will be used at boot. */
                    app(&o, "OK 0183 baud = %s stored; not applied now: %s "
                           "(used at the next boot)\r\n", vbuf, esp_err_to_name(e));
                }
                return (int)o.n;
            } else {
                hc_udp_notify_config_changed();
            }
            app(&o, "OK %s = %s (%s)\r\n%s\r\n", key, vbuf, what,
                live ? "" : "   stored - takes effect after REBOOT, the socket is already bound");
            return (int)o.n;
        }

        const param_t *pr = find_param(key);
        if (pr) {
            float v = 0.0f;
            if (!parse_num(vbuf, &v)) {
                err(&o, "value must be a number");
                return (int)o.n;
            }
            *pr->slot = v / pr->scale;
            if (strcasecmp(key, "DEC") == 0) {
                g_cfg.declination_set = true;      /* an explicit value is a legal one */
            }
            hc_cfg_sanitize();
            hc_cfg_save();
            app(&o, "OK %s = %.3f %s\r\n", pr->what, (double)*pr->slot,
                strcasecmp(key, "L") == 0 ? "m" : "deg");
            app(&o, "   (stored in NVS; effective on the next measurement)\r\n");
            return (int)o.n;
        }
        err(&o, "unknown parameter - CFG lists them");
    } else if ((rest = word(s, "GET"))) {
        if (!rest || !*rest) {
            err(&o, "GET needs a key (CFG lists them)");
            return (int)o.n;
        }
        char k[16];
        snprintf(k, sizeof k, "%s", ltrim((char *)rest));
        char *ke = k;
        while (*ke && !isspace((unsigned char)*ke)) {
            ke++;
        }
        *ke = '\0';
        const param_t *pr = find_param(k);
        if (pr) {
            app(&o, "%s=%.3f %s\r\n", pr->key, (double)(*pr->slot * pr->scale), pr->unit);
            return (int)o.n;
        }
        /* The network keys are readable too - but the two secrets come back as
         * 'set', never as the password. */
        if      (strcasecmp(k, "NAME")   == 0) { app(&o, "NAME=%s\r\n", g_cfg.dev_name); }
        else if (strcasecmp(k, "HOST")   == 0) { app(&o, "HOST=%s\r\n", g_cfg.mdns_host); }
        else if (strcasecmp(k, "UDPH")   == 0) { app(&o, "UDPH=%s\r\n", g_cfg.tlm_host); }
        else if (strcasecmp(k, "UDPP")   == 0) { app(&o, "UDPP=%u\r\n", (unsigned)g_cfg.tlm_port); }
        else if (strcasecmp(k, "UDPR")   == 0) { app(&o, "UDPR=%u\r\n", (unsigned)g_cfg.tlm_rate_hz); }
        else if (strcasecmp(k, "WEBP")   == 0) { app(&o, "WEBP=%u\r\n", (unsigned)g_cfg.web_port); }
        else if (strcasecmp(k, "CMDP")   == 0) { app(&o, "CMDP=%u\r\n", (unsigned)g_cfg.cmd_port); }
        else if (strcasecmp(k, "TXP")    == 0) { app(&o, "TXP=%u\r\n", (unsigned)g_cfg.max_tx_power); }
        else if (strcasecmp(k, "BAUD0183") == 0) {
            app(&o, "BAUD0183=%lu (driver currently at %lu bit/s)\r\n",
                (unsigned long)g_cfg.nmea0183_baud,
                (unsigned long)hc_nmea0183_baud());
        }
        else if (strcasecmp(k, "APCH")   == 0) { app(&o, "APCH=%u\r\n", (unsigned)g_cfg.ap_channel); }
        else if (strcasecmp(k, "SSID")   == 0) { app(&o, "SSID=%s\r\n", g_cfg.wifi_ssid); }
        else if (strcasecmp(k, "APSSID") == 0) { app(&o, "APSSID=%s\r\n", g_cfg.ap_ssid); }
        else if (strcasecmp(k, "SIP")    == 0) { app(&o, "SIP=%s\r\n", g_cfg.static_ip); }
        else if (strcasecmp(k, "WPASS")  == 0) { app(&o, "WPASS=%s\r\n",
                                                     g_cfg.wifi_pass[0] ? "set (not echoed)" : "unset"); }
        else if (strcasecmp(k, "APPASS") == 0) { app(&o, "APPASS=%s\r\n",
                                                     g_cfg.ap_pass[0] ? "set (not echoed)" : "open AP"); }
        else {
            err(&o, "unknown parameter - CFG lists them");
        }
    } else if ((rest = word(s, "SAVE"))) {
        (void)rest;
        hc_cfg_sanitize();
        ok(&o, (hc_cfg_save() == ESP_OK) ? "configuration stored in NVS"
                                        : "NVS write FAILED (see log)");
    } else if ((rest = word(s, "LOG"))) {
        const char *lvl = rest ? word(rest, "LEVEL") : NULL;
        if (lvl && *lvl == '=') {
            lvl++;
        }
        if (!lvl || !*lvl) {
            err(&o, "LOG LEVEL=<none|error|warn|info|debug|verbose>");
        } else {
            static const struct { const char *n; int v; } tbl[] = {
                { "none", ESP_LOG_NONE }, { "error", ESP_LOG_ERROR }, { "warn", ESP_LOG_WARN },
                { "info", ESP_LOG_INFO }, { "debug", ESP_LOG_DEBUG }, { "verbose", ESP_LOG_VERBOSE },
            };
            bool found = false;
            for (size_t i = 0; i < sizeof tbl / sizeof tbl[0]; i++) {
                if (strcasecmp(lvl, tbl[i].n) == 0) {
                    esp_log_level_set("*", (esp_log_level_t)tbl[i].v);
                    app(&o, "OK log level = %s\r\n", tbl[i].n);
                    found = true;
                    break;
                }
            }
            if (!found) {
                err(&o, "unknown log level");
            }
        }
    } else if ((rest = word(s, "NAME"))) {
        char host[HC_CFG_MDNS_MAX], mac[20];
        hc_cfg_mac_str(mac, sizeof mac);
        if (rest && *rest) {
            char nbuf[HC_CFG_NAME_MAX];
            snprintf(nbuf, sizeof nbuf, "%s", ltrim((char *)rest));
            char *ne = nbuf;
            while (*ne && !isspace((unsigned char)*ne)) {
                ne++;
            }
            *ne = '\0';
            if (strcasecmp(nbuf, "HOST") == 0) {
                nbuf[0] = '\0';
            } else if (strlen(nbuf) >= HC_CFG_NAME_MAX) {
                err(&o, "NAME too long (max 23 chars)");
                return (int)o.n;
            }
            hc_copy_str(g_cfg.dev_name, sizeof g_cfg.dev_name, nbuf);
            /* optional second token: HOST=... pins the mDNS label verbatim */
            const char *r2 = rest + strlen(nbuf);
            while (*r2 == ' ') { r2++; }
            if (strncasecmp(r2, "HOST=", 5) == 0) {
                char hbuf[HC_CFG_MDNS_MAX];
                snprintf(hbuf, sizeof hbuf, "%s", r2 + 5);
                char *he = hbuf;
                while (*he && !isspace((unsigned char)*he)) { he++; }
                *he = '\0';
                if (*hbuf && strcasecmp(hbuf, "AUTO") != 0) {
                    hc_copy_str(g_cfg.mdns_host, sizeof g_cfg.mdns_host, hbuf);
                } else {
                    g_cfg.mdns_host[0] = '\0';    /* AUTO = MAC-suffixed default */
                }
            }
            hc_cfg_mdns_host(host, sizeof host);
            hc_cfg_save();
            char msg[128];
            snprintf(msg, sizeof msg, "identity set: name='%s' -> http://%s.local/ (mac %s, stored)",
                     g_cfg.dev_name, host, mac);
            ok(&o, msg);
        } else {
            hc_cfg_mdns_host(host, sizeof host);
            app(&o, "NAME %s  mac=%s  url=http://%s.local/\r\n",
                g_cfg.dev_name[0] ? g_cfg.dev_name : "(unnamed)", mac, host);
            app(&o, "     set it: NAME stern  or  NAME stern HOST=stern  (HOST AUTO = MAC suffix)\r\n");
        }
    } else if ((rest = word(s, "REBOOT")) || (rest = word(s, "RESET1"))) {
        (void)rest;
        ok(&o, "rebooting");
        ESP_LOGW(TAG, "reboot requested over the command interface");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else if ((rest = word(s, "FACTORYRESET"))) {
        (void)rest;
        ok(&o, "erasing NVS and rebooting - the module comes back with compile-time defaults");
        ESP_LOGE(TAG, "FACTORY RESET requested: NVS will be erased");
        nvs_flash_erase();
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else {
        err(&o, "unknown command - send HELP");
    }

    if (o.trunc) {
        if (cap > 9) {
            snprintf(out + cap - 9, 9, " [trunc]");
            o.n = cap - 1;
        }
    }
    return (int)o.n;
}

bool hc_cmd_looks_like_command(const char *line)
{
    static const char *verbs[] = {
        "HELP", "ID", "STAT", "STATUS", "CFG", "GETCFG", "SET", "GET", "SV", "SAT",
        "IMU", "SENS", "NET", "CAL", "REINIT", "TLM", "TELEM", "WIFI", "LAN", "IP",
        "HDSEND", "SAVE", "LOG", "RAWLOG", /* Codex 2026-12-05 */
        "REBOOT", "FACTORYRESET", "RESET",
    };
    if (!line) {
        return false;
    }
    const char *s = line;
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    /* an NMEA sentence never starts with one of these, and our commands never
     * start with '$' or '!' */
    if (*s == '$' || *s == '!' || *s == '*') {
        return false;
    }
    for (size_t i = 0; i < sizeof verbs / sizeof verbs[0]; i++) {
        if (word(s, verbs[i]) != NULL) {
            return true;
        }
    }
    return false;
}
