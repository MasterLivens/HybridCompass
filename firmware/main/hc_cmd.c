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
#ifdef CONFIG_HC_ENABLE_WIFI
    app(o, "CFG SSID='%s'  SIP='%s'  TLM=%s host='%s' port=%u rate=%u Hz  CMD port=%u  WEB port=%u\r\n",
        g_cfg.wifi_ssid, g_cfg.static_ip, g_cfg.tlm_enabled ? "on" : "off",
        g_cfg.tlm_host, (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
        (unsigned)g_cfg.cmd_port, (unsigned)g_cfg.web_port);
#else
    app(o, "CFG network DISABLED (CONFIG_HC_ENABLE_WIFI=n) - rebuild with it on for "
           "the Web UI, the UDP telemetry push and the UDP command server\r\n");
#endif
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
    app(o, "STAT bus N2K tx=%lu err=%lu | 0183 tx=%lu rx=%lu\r\n",
        (unsigned long)hc_n2k_tx_frames(), (unsigned long)hc_n2k_tx_errors(),
        (unsigned long)hc_nmea0183_tx_lines(), (unsigned long)hc_nmea0183_rx_bytes());
#ifdef CONFIG_HC_ENABLE_WIFI
    app(o, "STAT net wifi=%s ip=%s rssi=%d | web=%s | tlm pkts=%lu bytes=%lu -> %s:%u @%u Hz | cmds=%lu\r\n",
        hc_wifi_connected() ? "up" : "down", hc_wifi_ip(), hc_wifi_rssi(),
        hc_web_running() ? "up" : "down",
        (unsigned long)hc_udp_tx_packets(), (unsigned long)hc_udp_tx_bytes(),
        g_cfg.tlm_host, (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
        (unsigned long)hc_udp_cmd_count());
#endif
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

/* Wi-Fi association is the one network setting that cannot be changed blindly: an
 * open hotspot, a wrong passphrase and a static IP outside the subnet all look
 * identical from here, so STATUS reports what the station actually reached. */
static void cmd_wifi(out_t *o, const char *rest)
{
    bool changed = false;
    const char *p = (rest != NULL && *rest != 0) ? rest : "STATUS";
    while (p != NULL && *p != 0) {
        const char *next;
        char val[HC_CFG_PASS_MAX];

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
        if ((next = word(p, "ON")) != NULL) {
            g_cfg.wifi_enable = true;
            changed = true;
            p = next;
            continue;
        }
        if ((next = word(p, "OFF")) != NULL) {
            g_cfg.wifi_enable = false;
            changed = true;
            hc_wifi_disconnect();
            p = next;
            continue;
        }
        if (word(p, "RECONNECT") != NULL) {
            hc_wifi_start();
            hc_wifi_set_credentials(NULL, NULL);
            ok(o, "reassociating with the stored credentials");
            return;
        }
        if (word(p, "STATUS") != NULL) {
            app(o, "WIFI %s ssid='%s' ip=%s rssi=%d  enabled=%s  build CONFIG_HC_ENABLE_WIFI=%s\r\n",
                hc_wifi_connected() ? "connected" : "down",
                g_cfg.wifi_ssid[0] ? g_cfg.wifi_ssid : "(none)",
                hc_wifi_ip(), hc_wifi_rssi(), g_cfg.wifi_enable ? "yes" : "no",
#ifdef CONFIG_HC_ENABLE_WIFI
                "y"
#else
                "n"
#endif
                );
            app(o, "     web port %u, command port udp/%u\r\n",
                (unsigned)g_cfg.web_port, (unsigned)g_cfg.cmd_port);
            return;
        }
        err(o, "unknown WIFI argument (SSID= PASS= SIP= ON OFF RECONNECT STATUS)");
        return;
    }
    if (changed) {
        hc_cfg_sanitize();
        hc_cfg_save();
        hc_wifi_set_credentials(NULL, NULL);
#ifdef CONFIG_HC_ENABLE_WIFI
        if (g_cfg.wifi_enable && g_cfg.wifi_ssid[0] != 0) {
            hc_wifi_start();
            ok(o, "Wi-Fi settings applied without a reboot (NET reports the result shortly)");
        } else {
            ok(o, "Wi-Fi settings stored; not joining (WIFI ON with an SSID to join)");
        }
#else
        ok(o, "Wi-Fi settings stored, but this build has CONFIG_HC_ENABLE_WIFI=n");
#endif
    }
}

/* ------------------------------------------------------------------- verbs */
static void cmd_help(out_t *o)
{
    app(o, "HC command protocol v1 (see firmware/PROTOCOL.md)\r\n"
           "  HELP ID STAT CFG SV [ant] IMU SENS NET\r\n"
           "  SET <K>=<V>   K: L(mm) HOF MYAW MRR MRP DEC (deg)\r\n"
           "  GET <K> | SAVE | FACTORYRESET | REBOOT\r\n"
           "  CAL START | CAL STOP | CAL STATUS      (same as a BOOT-key long press)\r\n"
           "  REINIT SENS | GNSS | ALL               (re-probe I2C / re-arm the rawx stream)\r\n"
           "  TLM [HOST=ip PORT=n RATE=hz ON OFF STATUS]\r\n"
           "  WIFI [SSID=x PASS=y SIP=ip ON OFF RECONNECT STATUS]\r\n"
           "  LOG LEVEL=<none|error|warn|info|debug|verbose>\r\n");
}

/* ------------------------------------------------------------------ dispatch */
int hc_cmd_exec(const char *line, char *out, size_t cap)
{
    out_t o = { out, 0, cap, false };
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';

    char buf[160];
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
    } else if ((rest = word(s, "NET"))) {
#ifdef CONFIG_HC_ENABLE_WIFI
        app(&o, "NET wifi=%s ssid='%s' ip=%s rssi=%d\r\n", hc_wifi_connected() ? "up" : "down",
            g_cfg.wifi_ssid, hc_wifi_ip(), hc_wifi_rssi());
        app(&o, "NET web=%s port=%u  cmd port=%u  tlm -> %s:%u @%u Hz\r\n",
            hc_web_running() ? "up" : "down", (unsigned)g_cfg.web_port,
            (unsigned)g_cfg.cmd_port, g_cfg.tlm_host, (unsigned)g_cfg.tlm_port,
            (unsigned)g_cfg.tlm_rate_hz);
#else
        (void)rest;
        err(&o, "network is compiled out (CONFIG_HC_ENABLE_WIFI=n)");
#endif
    } else if ((rest = word(s, "CAL"))) {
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
        } else if (word(rest, "STATUS")) {
            app(&o, "CAL %s n=%lu calibrated=%s offsets=(%.1f, %.1f, %.1f) scales=(%.3f, %.3f, %.3f)\r\n",
                g_cfg.cal_running ? "RUNNING" : "idle", (unsigned long)g_cfg.cal_n,
                g_cfg.mag_calibrated ? "yes" : "no",
                (double)g_cfg.mag_offset[0], (double)g_cfg.mag_offset[1], (double)g_cfg.mag_offset[2],
                (double)g_cfg.mag_scale[0], (double)g_cfg.mag_scale[1], (double)g_cfg.mag_scale[2]);
        } else {
            err(&o, "CAL needs START | STOP | STATUS");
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
            strcasecmp(key, "SIP") == 0) {
#ifdef CONFIG_HC_ENABLE_WIFI
            if (strcasecmp(key, "SSID") == 0) {
                hc_copy_str(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, vbuf);
            } else if (strcasecmp(key, "WPASS") == 0) {
                hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, vbuf);
            } else {
                hc_copy_str(g_cfg.static_ip, sizeof g_cfg.static_ip, vbuf);
            }
            hc_cfg_sanitize();
            hc_cfg_save();
            ok(&o, "Wi-Fi settings stored - REBOOT (or power cycle) to reconnect");
#else
            err(&o, "Wi-Fi is compiled out (CONFIG_HC_ENABLE_WIFI=n)");
#endif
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
        if (!pr) {
            err(&o, "unknown parameter");
            return (int)o.n;
        }
        app(&o, "%s=%.3f %s\r\n", pr->key, (double)(*pr->slot * pr->scale), pr->unit);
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
        "IMU", "SENS", "NET", "CAL", "REINIT", "TLM", "TELEM", "WIFI", "LAN",
        "SAVE", "LOG",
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
