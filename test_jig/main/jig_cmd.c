/**
 * jig_cmd.c — text commands for remote debugging of the test-jig controller.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_cmd.h"
#include "jig_compass.h"
#include "jig_log.h"
#include "jig_motor.h"
#include "jig_ota.h"
#include "jig_sensor.h"
#include "jig_test.h"
#include "jig_wifi.h"

typedef struct { char *p; size_t n, cap; } out_t;

static void reboot_cb(void *arg)
{
    (void)arg;
    esp_restart();
}

static void app(out_t *o, const char *fmt, ...)
{
    if (o->n >= o->cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(o->p + o->n, o->cap - o->n, fmt, ap);
    va_end(ap);
    if (w > 0) {
        o->n += ((size_t)w < o->cap - o->n) ? (size_t)w : (o->cap - o->n - 1);
    }
}

static const char *ltrim(const char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    return s;
}

/* Match a keyword followed by end/space/'='; returns the rest after it. */
static const char *word(const char *s, const char *w)
{
    size_t i = 0;
    if (!s) return NULL;
    while (w[i] && s[i] && toupper((unsigned char)s[i]) == toupper((unsigned char)w[i])) {
        i++;
    }
    if (w[i] != '\0') return NULL;
    if (s[i] != '\0' && !isspace((unsigned char)s[i]) && s[i] != '=') return NULL;
    if (s[i] == '=') i++;
    return ltrim(s + i);
}

static bool kv_num(const char *s, const char *key, float *v)
{
    if (!s || !key || !v) return false;
    const size_t kl = strlen(key);
    for (const char *p = s; *p; p++) {
        if (strncasecmp(p, key, kl) == 0 && p[kl] == '=') {
            char *end = NULL;
            const float x = strtof(p + kl + 1, &end);
            if (end != p + kl + 1) {
                *v = x;
                return true;
            }
        }
    }
    return false;
}

static bool parse_float(const char *p, float *v, const char **rest)
{
    p = ltrim(p);
    if (!*p) return false;
    char *end = NULL;
    const float x = strtof(p, &end);
    if (end == p) return false;
    *v = x;
    if (rest) *rest = ltrim(end);
    return true;
}

static int hex_nibble(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex_bytes(const char *s, uint8_t *out, size_t max, size_t *n)
{
    size_t cnt = 0;
    int hi = -1;
    for (const char *p = s; *p; p++) {
        if (isspace((unsigned char)*p) || *p == ',' || *p == ':') {
            continue;
        }
        const int h = hex_nibble((unsigned char)*p);
        if (h < 0) return false;
        if (hi < 0) {
            hi = h;
        } else {
            if (cnt >= max) return false;
            out[cnt++] = (uint8_t)((hi << 4) | h);
            hi = -1;
        }
    }
    if (hi >= 0) return false;
    *n = cnt;
    return cnt > 0;
}

static void motor_summary(out_t *o)
{
    jig_motor_status_t m;
    jig_motor_status_get(&m);
    const int64_t now = esp_timer_get_time();
    app(o, "MOTOR %s  pos=%s  raw=%lu neg=%d  flags=0x%02X en=%d reached=%d stall=%d  %s\r\n",
        m.online ? "ONLINE" : "OFFLINE",
        m.pos_valid ? "valid" : "invalid",
        (unsigned long)m.pos_raw, (int)m.pos_neg, m.flags,
        m.enabled, m.reached, m.stall, m.ver_known ? m.ver_text : "ver=?");
    if (m.pos_valid) {
        app(o, "  position: table=%.2f deg  motor_shaft=%.2f deg  (raw=%lu neg=%d)\r\n",
            (double)m.pos_deg, (double)m.pos_motor_deg,
            (unsigned long)m.pos_raw, (int)m.pos_neg);
    }
    if (m.last_ok_us) {
        app(o, "  last_ok=%lld ms ago  ok=%lu err=%lu timeout=%lu\r\n",
            (long long)((now - m.last_ok_us) / 1000LL),
            (unsigned long)m.rx_ok, (unsigned long)m.rx_err, (unsigned long)m.timeouts);
    }
    app(o, "  last_rx: %s\r\n  last_err: %s\r\n", m.last_rx_hex, m.last_err);
}

static void status_summary(out_t *o)
{
    jig_wifi_status_t w;
    jig_wifi_status(&w);
    jig_motor_status_t m;
    jig_motor_status_get(&m);
    const int64_t up_s = esp_timer_get_time() / 1000000LL;
    app(o, "JIG up=%llds  STA '%s' %s ip=%s rssi=%d  AP '%s' ip=%s\r\n",
        (long long)up_s, w.ssid, w.sta_connected ? "up" : "down", w.sta_ip, w.rssi,
        w.ap_ssid, w.ap_ip);
    app(o, "  motor=%s pos=%s(%.2f deg table) flags=0x%02X %s\r\n",
        m.online ? "ONLINE" : "OFFLINE",
        m.pos_valid ? "valid" : "invalid",
        m.pos_valid ? (double)m.pos_deg : 0.0, m.flags,
        m.ver_known ? m.ver_text : "ver=?");
    const int64_t le = jig_sensor_last_edge_us();
    app(o, "  sensor DO=%s edges=%lu last_edge=%s\r\n",
        jig_sensor_level() ? "BLOCKED(H)" : "open(L)",
        (unsigned long)jig_sensor_edges(),
        le ? "seen" : "never");
    jig_compass_state_t c;
    jig_compass_status(&c);
    app(o, "  compass %s host=%s valid=%d src=%s hdg_mag=%s hdg_true=%s magcal=%s\r\n",
        c.online ? "ONLINE" : "OFFLINE", c.host,
        c.valid ? 1 : 0, c.src[0] ? c.src : "?",
        c.has_mag ? "num" : "null", c.has_true ? "num" : "null",
        c.magcal[0] ? c.magcal : "?");
    jig_test_status_t ts;
    jig_test_status_get(&ts);
    app(o, "  test %s%s: %s\r\n",
        ts.running ? "RUNNING" : (ts.done ? "DONE" : "idle"),
        ts.aborted ? " (aborted)" : "", ts.msg);
    app(o, "  heap internal=%u  free=%u\r\n",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

/* ITR9606 edge homing: rotate slowly in the chosen direction until the vane
 * first blocks the slot (HIGH); if already blocked, wait for it to clear and
 * then take the next rising edge. Stop immediately, zero the motor position
 * counter (0A), and leave the table at that repeatable home point.
 * Returns true on success. Blocks while searching (low SPD; bounded MAX/TIMEOUT). */
static bool motor_home(out_t *o, float rpm, float dir, float max_deg, float timeout_s)
{
    if (!isfinite(rpm) || rpm < 1.0f) rpm = 10.0f;
    if (rpm > 100.0f) rpm = 100.0f;
    const float d = (dir < 0.0f) ? -1.0f : 1.0f;
    if (!isfinite(max_deg) || max_deg < 10.0f) max_deg = 370.0f;
    if (max_deg > 400.0f) max_deg = 400.0f;
    const double ratio = (g_jcfg.gear_ratio > 0.01f) ? (double)g_jcfg.gear_ratio : 6.0;
    const double table_dps = (double)rpm * 6.0 / ratio;   /* Emm RPM -> table deg/s */
    double auto_to = (double)max_deg / (table_dps > 0.01 ? table_dps : 1.0) + 6.0;
    if (timeout_s <= 0.0f || !isfinite(timeout_s)) timeout_s = (float)auto_to;
    if (timeout_s < 5.0f) timeout_s = 5.0f;
    if (timeout_s > 180.0f) timeout_s = 180.0f;

    const bool start_blocked = jig_sensor_level();
    bool saw_open = !start_blocked;
    char msg[192];
    const esp_err_t e = jig_motor_move_rel(d * max_deg, rpm, (int)g_jcfg.move_acc,
                                           msg, sizeof msg);
    if (e != ESP_OK) {
        app(o, "ERR HOME move failed: %s\r\n", msg);
        return false;
    }
    app(o, "HOME searching %.0f deg %s at %.0f RPM (timeout %.0f s, sensor level=%d edges=%lu)...\r\n",
        (double)max_deg, d > 0 ? "+" : "-", (double)rpm, (double)timeout_s,
        jig_sensor_level() ? 1 : 0, (unsigned long)jig_sensor_edges());

    const int64_t deadline = esp_timer_get_time() + (int64_t)(timeout_s * 1000000.0f);
    bool found = false;
    while (esp_timer_get_time() < deadline) {
        if (jig_sensor_level()) {
            if (saw_open) {
                found = true;
                break;
            }
        } else {
            saw_open = true;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    if (found) {
        char stop_msg[96] = "";
        (void)jig_motor_stop(stop_msg, sizeof stop_msg);
        vTaskDelay(pdMS_TO_TICKS(80));
        char zero_msg[96] = "";
        const esp_err_t ze = jig_motor_zero(zero_msg, sizeof zero_msg);
        char pos_msg[96] = "";
        (void)jig_motor_read_pos(pos_msg, sizeof pos_msg);
        jig_motor_status_t st;
        jig_motor_status_get(&st);
        app(o, "OK HOME edge found (dir=%+d spd=%.0f rpm max=%.0f deg) - %s, %s, pos=%.2f deg (%s)\r\n",
            d > 0 ? 1 : -1, (double)rpm, (double)max_deg,
            ze == ESP_OK ? "counter zeroed" : "ZERO FAILED",
            stop_msg, (double)st.pos_deg, pos_msg);
        return ze == ESP_OK;
    }

    char stop_msg[96] = "";
    (void)jig_motor_stop(stop_msg, sizeof stop_msg);
    app(o, "ERR HOME timeout/no sensor edge after %.0f s (level=%d edges=%lu) - motor stopped, counter NOT zeroed\r\n",
        (double)timeout_s, jig_sensor_level() ? 1 : 0,
        (unsigned long)jig_sensor_edges());
    return false;
}

static void cmd_motor(out_t *o, const char *rest)
{
    if (!rest || !*rest || word(rest, "STATUS")) {
        motor_summary(o);
        return;
    }
    if (word(rest, "CFG")) {
        const char *p = word(rest, "CFG");
        float f = 0.0f;
        bool changed = false;
        if (kv_num(rest, "STEPS", &f)) {
            g_jcfg.steps_per_rev = (uint32_t)f; changed = true;
        }
        if (kv_num(rest, "RATIO", &f)) {
            g_jcfg.gear_ratio = f; changed = true;
        }
        if (kv_num(rest, "INVERT", &f)) {
            g_jcfg.dir_invert = (f != 0.0f); changed = true;
        }
        if (kv_num(rest, "SPD", &f)) {
            g_jcfg.move_rpm = (uint16_t)f; changed = true;
        }
        if (kv_num(rest, "ACC", &f)) {
            g_jcfg.move_acc = (uint8_t)f; changed = true;
        }
        (void)p;
        if (changed) {
            jig_cfg_save();
        }
        app(o, "MOTOR CFG steps_per_rev=%lu gear_ratio=%.4f invert=%d rpm=%u acc=%u%s\r\n",
            (unsigned long)g_jcfg.steps_per_rev, (double)g_jcfg.gear_ratio,
            (int)g_jcfg.dir_invert, (unsigned)g_jcfg.move_rpm, (unsigned)g_jcfg.move_acc,
            changed ? " (stored)" : "");
        return;
    }

    char msg[256];
    esp_err_t e = ESP_OK;
    if (word(rest, "ENABLE")) {
        e = jig_motor_enable(true, msg, sizeof msg);
    } else if (word(rest, "DISABLE")) {
        e = jig_motor_enable(false, msg, sizeof msg);
    } else if (word(rest, "STOP")) {
        e = jig_motor_stop(msg, sizeof msg);
    } else if (word(rest, "ZERO")) {
        e = jig_motor_zero(msg, sizeof msg);
    } else if (word(rest, "POS")) {
        e = jig_motor_read_pos(msg, sizeof msg);
    } else if (word(rest, "STATUS")) {
        e = jig_motor_read_status(msg, sizeof msg);
    } else if (word(rest, "VER")) {
        e = jig_motor_read_version(msg, sizeof msg);
    } else if (word(rest, "HOME")) {
        float rpm = (float)g_jcfg.move_rpm;
        float dir = 1.0f, max_deg = 370.0f, timeout = 0.0f;
        (void)kv_num(rest, "SPD", &rpm);
        (void)kv_num(rest, "DIR", &dir);
        (void)kv_num(rest, "MAX", &max_deg);
        (void)kv_num(rest, "TIMEOUT", &timeout);
        (void)motor_home(o, rpm, dir, max_deg, timeout);
        return;
    } else if (word(rest, "MOVE") || word(rest, "JOG")) {
        const bool abs_move = (word(rest, "MOVE") != NULL);
        const char *p = abs_move ? word(rest, "MOVE") : word(rest, "JOG");
        float deg = 0.0f;
        if (!parse_float(p, &deg, NULL)) {
            app(o, "ERR usage: MOTOR MOVE <deg> [SPD=rpm ACC=n] | MOTOR JOG <deg> [SPD=rpm ACC=n]\r\n");
            return;
        }
        float rpm = (float)g_jcfg.move_rpm;
        float accf = (float)g_jcfg.move_acc;
        (void)kv_num(rest, "SPD", &rpm);
        (void)kv_num(rest, "ACC", &accf);
        e = abs_move ? jig_motor_move_abs(deg, rpm, (int)accf, msg, sizeof msg)
                     : jig_motor_move_rel(deg, rpm, (int)accf, msg, sizeof msg);
    } else if (word(rest, "RAW")) {
        const char *p = word(rest, "RAW");
        uint8_t tx[32];
        size_t n = 0;
        if (!parse_hex_bytes(p, tx, sizeof tx, &n)) {
            app(o, "ERR usage: MOTOR RAW <hex bytes>  (e.g. 01 36 6B)\r\n");
            return;
        }
        char rx_hex[192] = "";
        e = jig_motor_raw(tx, n, rx_hex, sizeof rx_hex, 300);
        if (e == ESP_OK) {
            app(o, "RAW tx_len=%u rx=%s\r\n", (unsigned)n, rx_hex[0] ? rx_hex : "(no response)");
        } else {
            app(o, "ERR raw: %s\r\n", esp_err_to_name(e));
        }
        return;
    } else {
        app(o, "ERR unknown MOTOR subcommand - try HELP\r\n");
        return;
    }
    app(o, "%s\r\n", msg);
}

static void cmd_wifi(out_t *o, const char *rest)
{
    jig_wifi_status_t w;
    if (!rest || !*rest || word(rest, "STATUS")) {
        jig_wifi_status(&w);
        app(o, "WIFI STA %s ssid='%s' ip=%s rssi=%d  AP '%s' ip=%s\r\n",
            w.sta_connected ? "UP" : "DOWN", w.ssid, w.sta_ip, w.rssi,
            w.ap_ssid, w.ap_ip);
        return;
    }
    if (word(rest, "RECONNECT")) {
        jig_wifi_apply_config();
        app(o, "OK reconnect requested\r\n");
        return;
    }
    /* WIFI SSID=<text> PASS=<text>  (tokens separated by spaces) */
    char buf[160];
    snprintf(buf, sizeof buf, "%s", rest);
    bool changed = false;
    for (char *tok = strtok(buf, " \t"); tok; tok = strtok(NULL, " \t")) {
        if (strncasecmp(tok, "SSID=", 5) == 0) {
            snprintf(g_jcfg.wifi_ssid, sizeof g_jcfg.wifi_ssid, "%s", tok + 5);
            changed = true;
        } else if (strncasecmp(tok, "PASS=", 5) == 0) {
            snprintf(g_jcfg.wifi_pass, sizeof g_jcfg.wifi_pass, "%s", tok + 5);
            changed = true;
        }
    }
    if (!changed) {
        app(o, "ERR usage: WIFI SSID=<ssid> PASS=<pass> | WIFI STATUS | WIFI RECONNECT\r\n");
        return;
    }
    jig_cfg_save();
    jig_wifi_apply_config();
    jig_wifi_status(&w);
    app(o, "OK wifi stored: ssid='%s' - applying; AP stays on %s\r\n",
        g_jcfg.wifi_ssid, w.ap_ip);
}

int jig_cmd_exec(const char *line, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    out_t o = { out, 0, cap };
    if (!line) {
        return 0;
    }
    const char *s = ltrim(line);
    if (!*s) {
        return 0;
    }
    const char *rest;

    if (word(s, "HELP") || word(s, "?")) {
        app(&o,
            "Commands:\r\n"
            "  HELP | STAT | IP | OTA | REBOOT\r\n"
            "  MOTOR                  status summary\r\n"
            "  MOTOR POS | STATUS | VER\r\n"
            "  MOTOR ENABLE | DISABLE | STOP | ZERO\r\n"
            "  MOTOR MOVE <deg 0..360> [SPD=rpm ACC=n]   absolute\r\n"
            "  MOTOR HOME [SPD=rpm DIR=1|-1 MAX=deg TIMEOUT=s]  sensor edge home + zero\r\n"
            "  MOTOR JOG <deg> [SPD=rpm ACC=n]            relative\r\n"
            "  MOTOR CFG [STEPS=n RATIO=f INVERT=0|1 SPD=rpm ACC=n]\r\n"
            "  MOTOR RAW <hex>        send raw bytes, dump reply (e.g. 01 36 6B)\r\n"
            "  SENSOR | SENSOR CLEAR\r\n"
            "  WIFI STATUS | WIFI SSID=<ssid> PASS=<pass> | WIFI RECONNECT\r\n"
            "  COMPASS [STATUS] | COMPASS HOST=<compass-ip>\r\n"
            "  TEST MAG|GNSS|INTEG [STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10] | TEST STATUS | TEST STOP\r\n"
            "  LOG | LOG CLEAR\r\n");
    } else if (word(s, "STAT") || word(s, "STATUS")) {
        status_summary(&o);
    } else if (word(s, "IP")) {
        jig_wifi_status_t w;
        jig_wifi_status(&w);
        app(&o, "IP sta=%s (%s)  ap=%s\r\n", w.sta_ip,
            w.sta_connected ? "up" : "down", w.ap_ip);
    } else if ((rest = word(s, "MOTOR"))) {
        cmd_motor(&o, rest);
    } else if ((rest = word(s, "SENSOR"))) {
        if (rest && word(rest, "CLEAR")) {
            jig_sensor_clear();
            app(&o, "OK sensor edge count cleared\r\n");
        } else {
            const int64_t le = jig_sensor_last_edge_us();
            const int64_t now = esp_timer_get_time();
            app(&o, "SENSOR DO=%d (%s) edges=%lu last_edge=%s",
                jig_sensor_level() ? 1 : 0,
                jig_sensor_level() ? "BLOCKED/HIGH" : "open/LOW",
                (unsigned long)jig_sensor_edges(),
                le ? "" : "never\r\n");
            if (le) {
                app(&o, "%lld ms ago\r\n", (long long)((now - le) / 1000LL));
            }
        }
    } else if ((rest = word(s, "WIFI"))) {
        cmd_wifi(&o, rest);
    } else if ((rest = word(s, "COMPASS"))) {
        if (rest && *rest && word(rest, "HOST")) {
            float dummy;
            (void)dummy;
            /* HOST=<ip> is a string, parse directly rather than kv_num */
            const char *hp = strchr(rest, '=');
            if (!hp) {
                app(&o, "ERR usage: COMPASS HOST=<ip> | COMPASS STATUS\r\n");
            } else {
                char hbuf[40];
                snprintf(hbuf, sizeof hbuf, "%s", hp + 1);
                char *e = hbuf;
                while (*e && !isspace((unsigned char)*e)) e++;
                *e = '\0';
                snprintf(g_jcfg.compass_host, sizeof g_jcfg.compass_host, "%s", hbuf);
                jig_cfg_save();
                jig_compass_set_host(g_jcfg.compass_host);
                app(&o, "OK compass host=%s (stored)\r\n", g_jcfg.compass_host);
            }
        } else {
            jig_compass_state_t c;
            jig_compass_status(&c);
            app(&o, "COMPASS %s host=%s valid=%d src=%s magcal=%s mag=%.2f true=%.2f cal=%.2f raw=%.2f\r\n",
                c.online ? "ONLINE" : "OFFLINE", c.host, c.valid ? 1 : 0,
                c.src[0] ? c.src : "?", c.magcal[0] ? c.magcal : "?",
                (double)(c.has_mag ? c.hdg_mag : NAN),
                (double)(c.has_true ? c.hdg_true : NAN),
                (double)(c.has_cal ? c.magcalhd : NAN),
                (double)(c.has_raw ? c.maghdg : NAN));
            if (c.online) {
                app(&o, "  last_ok=%lld ms ago ok=%lu err=%lu\r\n",
                    (long long)((esp_timer_get_time() - c.ts_us) / 1000LL),
                    (unsigned long)c.polls_ok, (unsigned long)c.polls_err);
            }
            if (c.last_err[0]) app(&o, "  last_err: %s\r\n", c.last_err);
        }
    } else if ((rest = word(s, "TEST"))) {
        jig_test_status_t ts;
        jig_test_status_get(&ts);
        if (!rest || !*rest || word(rest, "STATUS")) {
            app(&o, "TEST %s%s kind=%s idx=%d/%d rows=%d msg=%s\r\n",
                ts.running ? "RUNNING" : (ts.done ? "DONE" : "IDLE"),
                ts.aborted ? " (ABORTED)" : "", ts.kind, ts.idx + 1, ts.total,
                ts.rows, ts.msg);
            if (ts.have_mag_stats) {
                app(&o, "  MAG RMS=%.2f deg max=%.2f deg\r\n",
                    (double)ts.rms_mag, (double)ts.max_mag);
            }
            if (ts.have_true_stats) {
                app(&o, "  TRUE RMS=%.2f deg max=%.2f deg\r\n",
                    (double)ts.rms_true, (double)ts.max_true);
            }
            if (ts.have_magcal_stats) {
                app(&o, "  MAGCAL RMS=%.2f deg max=%.2f deg\r\n",
                    (double)ts.rms_magcal, (double)ts.max_magcal);
            }
        } else if (word(rest, "STOP") || word(rest, "ABORT")) {
            jig_test_stop();
            app(&o, "OK test stop requested\r\n");
        } else {
            const char *kind = NULL;
            if (word(rest, "MAG")) kind = "MAG";
            else if (word(rest, "GNSS")) kind = "GNSS";
            else if (word(rest, "INTEG")) kind = "INTEG";
            if (!kind) {
                app(&o, "ERR TEST wants MAG|GNSS|INTEG [STEP= DWELL= RPM=] | STATUS | STOP\r\n");
                return (int)o.n;
            }
            float step = 30.0f, dwell = 1.5f, rpm = (float)g_jcfg.move_rpm, settle = 0.35f, quiet = 0.0f;
            (void)kv_num(rest, "STEP", &step);
            (void)kv_num(rest, "DWELL", &dwell);
            (void)kv_num(rest, "RPM", &rpm);
            (void)kv_num(rest, "SETTLE", &settle);
            (void)kv_num(rest, "QUIET", &quiet);
            char msg[192];
            const esp_err_t e = jig_test_start(kind, step, dwell, rpm, settle, quiet, msg, sizeof msg);
            app(&o, "%s\r\n", msg);
            (void)e;
        }
    } else if ((rest = word(s, "LOG"))) {
        if (rest && word(rest, "CLEAR")) {
            jig_log_capture_clear();
            app(&o, "OK log ring cleared\r\n");
        } else {
            uint32_t next = 0;
            const size_t room = (cap > 64) ? (cap - 64) : 0;
            const size_t n = jig_log_tail(0, out + o.n, room, &next);
            o.n += n;
            app(&o, "\r\nLOG seq=%lu dropped=%lu\r\n",
                (unsigned long)next, (unsigned long)jig_log_dropped());
        }
    } else if (word(s, "OTA")) {
        char ota[96] = "";
        jig_ota_report(ota, sizeof ota);
        app(&o, "OTA %s\r\n", ota);
    } else if (word(s, "REBOOT")) {
        app(&o, "OK rebooting in 800 ms\r\n");
        static esp_timer_handle_t t;
        if (!t) {
            const esp_timer_create_args_t ta = { .callback = reboot_cb, .name = "reboot" };
            if (esp_timer_create(&ta, &t) != ESP_OK) {
                t = NULL;
                esp_restart();
            }
        }
        esp_timer_start_once(t, 800000);
    } else {
        app(&o, "ERR unknown command - try HELP\r\n");
    }
    return (int)o.n;
}
