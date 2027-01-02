/**
 * cmd_stubs.c — fakes for everything hc_cmd.c calls outside the config layer.
 *
 * The command interpreter is deliberately testable: hc_cmd.c + the real hc_cfg.c
 * link against these stubs on the host, so PROTOCOL.md's grammar, clamping and
 * "answer first, act second" behaviour are pinned by tests rather than by a
 * serial console. Every counter here is asserted in hc_cmd_test.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"

#include "gnss_rx.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_capture.h" /* Codex 2026-12-05 */

/* Capture ring is exercised independently in raw_capture_test.c. */
int hc_capture_command(const char *arg, char *out, size_t cap)
{ (void)arg; return snprintf(out, cap, "RAWSTAT stub\r\n"); }
#include "hc_pps.h"
#include "hc_tlm.h"
#include "hc_types.h"
#include "hc_udp.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "imu_mag.h"
#include "nav_out.h"
#include "solver.h"

/* hc_cmd.c reads the receiver counters straight out of this array. */
hc_gnss_t g_gnss[2];

/* ------------------------------------------------------- what the test watches */
int t_cfg_save, t_udp_notify, t_gnss_rearm, t_gnss_ant = -1;
int t_wifi_start, t_wifi_creds, t_wifi_apply, t_wifi_mode, t_wifi_mode_last = -1;
int t_restart, t_sensors_init, t_nvs_commit;
char t_last_ssid[64];

/* --------------------------------------------------------------- ESP-IDF bits */
int64_t esp_timer_get_time(void) { return 1234567890LL; }
const char *esp_err_to_name(esp_err_t e) { (void)e; return "STUB"; }
unsigned long heap_caps_get_free_size(unsigned caps) { (void)caps; return 102400; }
unsigned long heap_caps_get_total_size(unsigned caps) { (void)caps; return 204800; }
void *heap_caps_calloc(size_t n, size_t d, unsigned caps) { (void)caps; return calloc(n, d); }
int esp_reset_reason(void) { return 1; }
const char *esp_get_idf_version(void) { return "5.4.0-host"; }
void esp_restart(void) { t_restart++; }
void vTaskDelay(TickType_t t) { (void)t; }

/* NVS: every read misses, so hc_cfg_load() leaves the Kconfig defaults alone. */
esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_flash_erase(void) { return ESP_OK; }
esp_err_t nvs_open(const char *ns, int mode, unsigned *out)
{
    (void)ns; (void)mode;
    *out = 1;
    return ESP_OK;
}
void nvs_close(unsigned h) { (void)h; }
esp_err_t nvs_get_u32(unsigned h, const char *k, uint32_t *v) { (void)h; (void)k; (void)v; return 0x1102; }
esp_err_t nvs_get_str(unsigned h, const char *k, char *v, size_t *n) { (void)h; (void)k; (void)v; (void)n; return 0x1102; }
esp_err_t nvs_set_u32(unsigned h, const char *k, uint32_t v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_set_str(unsigned h, const char *k, const char *v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_commit(unsigned h) { (void)h; t_nvs_commit++; return ESP_OK; }

/* ------------------------------------------------------------------ modules */
hc_nav_t hc_solver_nav(void)
{
    hc_nav_t n;
    memset(&n, 0, sizeof n);
    n.heading_true_deg = 211.20f;
    n.heading_mag_deg  = 283.76f;
    n.roll_deg = -1.2f;
    n.pitch_deg = 2.3f;
    n.rot_rads = 0.0175f;                    /* ~1 deg/s */
    n.src = HC_SRC_GNSS;
    n.valid = true;
    n.mag_valid = false;
    n.declination_set = true;
    return n;
}

hc_solver_diag_t hc_solver_diag(void)
{
    hc_solver_diag_t d;
    memset(&d, 0, sizeof d);
    d.fix = true;
    d.n_sat = 12;
    d.n_dd = 11;
    d.rms_cycles = 0.0421f;
    d.second_rms_cycles = 0.19f;
    d.second_sep_deg = 155.0f;
    d.dd_sigma_cycles = 0.208f;
    d.dd_sigma_n = 1234;
    d.best_heading_deg = 211.2f;
    d.best_pitch_deg = 1.3f;
    d.accepted_fix_deg = 211.2f;
    d.mag_heading_raw_deg = 283.76f;
    d.mag_calibrated = false;
    d.n_chan_in = 42;
    d.n_snr_ok = 30;
    d.n_pair_ok = 20;
    d.n_geo_ok = 13;
    d.n_elev_ok = 13;
    d.n_inlier = 10;
    d.n_outlier = 1;
    d.worst_res_cycles = 0.148f;
    return d;
}

static hc_sensor_stat_t s_stat;
const hc_sensor_stat_t *hc_sensors_status(void)
{
    s_stat.mag_present = true;
    s_stat.mag_last[0] = 5.0f;
    s_stat.mag_last[1] = 22.0f;
    s_stat.mag_last[2] = -30.0f;
    s_stat.mag_temp_c = 31.4f;
    snprintf(s_stat.whoami_txt, sizeof s_stat.whoami_txt, "ISM330DHCX @0x6B who=0x6B");
    return &s_stat;
}

esp_err_t hc_sensors_init(hc_sensor_stat_t *out)
{
    t_sensors_init++;
    if (out) {
        memset(out, 0, sizeof *out);
    }
    return ESP_OK;
}

static hc_pps_stat_t s_pps[2];
const hc_pps_stat_t *hc_pps_status(int ant)
{
    s_pps[ant].n_edges = 100;
    s_pps[ant].jitter_ns = 12;
    s_pps[ant].locked = true;
    s_pps[ant].skew_ns = 3;
    return &s_pps[ant];
}

uint32_t hc_n2k_tx_frames(void) { return 1000; }
uint32_t hc_n2k_tx_errors(void) { return 0; }
uint32_t hc_nmea0183_tx_lines(void) { return 500; }
uint32_t hc_nmea0183_rx_bytes(void) { return 0; }
uint32_t hc_nmea0183_cmd_count(void) { return 7; }

/* The 0183 line rate is applied on the fly now; the stub records it so a test can
 * assert the command actually reached the driver instead of only NVS. */
static uint32_t g_nmea_baud = 4800;
esp_err_t  hc_nmea0183_set_baud(uint32_t baud) { g_nmea_baud = baud; return ESP_OK; }
uint32_t   hc_nmea0183_baud(void) { return g_nmea_baud; }
uint32_t   nmea0183_stub_baud(void) { return g_nmea_baud; }

bool hc_gnss_snapshot(int ant, hc_epoch_t *out)
{
    (void)ant;
    memset(out, 0, sizeof *out);
    out->have_raw = true;
    out->have_geo = true;
    out->nchan = 3;
    out->ngeo = 3;
    /* A tiny but plausible sky: two GEO-ish high satellites and one low. */
    static const struct { uint16_t key; int8_t el; int16_t az; uint8_t cno; uint8_t snr; } sky[] = {
        { 1, 67, 60, 32, 43 }, { 10, 21, -140, 26, 34 }, { 205, 55, 120, 45, 51 },
    };
    for (int i = 0; i < 3; i++) {
        out->geo[i].key = sky[i].key;
        out->geo[i].elev = sky[i].el;
        out->geo[i].azim = sky[i].az;
        out->geo[i].cno = sky[i].cno;
        out->geo[i].pseudorange = 20316600.0;
        out->chan[i].key = sky[i].key;
        out->chan[i].snr = sky[i].snr;
        out->chan[i].lock = 11;
        out->chan[i].sig = 0x0002;
        out->chan[i].carr_frac = 0.84f + (float)i * 0.05f;
    }
    return true;
}

esp_err_t hc_gnss_enable_stream(int ant, bool on)
{
    (void)on;
    t_gnss_rearm++;
    t_gnss_ant = ant;
    return ESP_OK;
}

/* HDSEND: remember the frame so the test can check the byte-level result, and
 * answer like the module does - CFG frames ACK-OK, unknown class NAKs. */
int      t_hdsend_n;                 /* how many frames were sent */
int      t_hdsend_cls, t_hdsend_id;  /* last frame */
int      t_hdsend_paylen;
uint8_t  t_hdsend_pay[24];
esp_err_t hc_gnss_send_raw(int ant, uint8_t cls, uint8_t id, const uint8_t *pay, size_t pay_len)
{
    if (ant < 0 || ant > 1 || pay_len > sizeof t_hdsend_pay) {
        return ESP_ERR_INVALID_ARG;
    }
    t_hdsend_n++;
    t_hdsend_cls = cls;
    t_hdsend_id = id;
    t_hdsend_paylen = (int)pay_len;
    memcpy(t_hdsend_pay, pay, pay_len);
    return ESP_OK;
}
/* Time-base state of a healthy, 1PPS-paired bench. hc_cmd_test.c asserts the STAT
 * lines quote it, so the diagnostics that explain a missing GNSS angle cannot
 * silently disappear. Note the deliberate mismatch: the receivers' own epoch
 * counters differ by 2.2 s while the pulses agree to 7 us - exactly what the bench
 * measures, and exactly why the pulse is the pairing key. */
void hc_gnss_pair_diag(hc_pair_diag_t *out)
{
    static hc_pair_diag_t d;
    d.t1 = 12345.1;   d.t2 = 12342.9;   d.dt_s = 2.2;
    d.age1_ms = 120;  d.age2_ms = 135;
    d.n_chan1 = 31;   d.n_chan2 = 30;
    d.n_ok = 41;      d.n_fail = 7;
    d.why = "ok";
    d.used_pps = true;  d.dt_pps_ms = 0.007;  d.edge_diff = 0;
    d.pps_edges1 = 410; d.pps_edges2 = 410;
    d.lock1 = true;     d.lock2 = true;
    d.lock_ok1 = 400;   d.lock_bad1 = 0;
    d.lock_ok2 = 398;   d.lock_bad2 = 1;
    d.resid1_ms = 0.4;  d.resid2_ms = -0.3;
    d.emit1_ms = 21.0;  d.emit2_ms = 24.0;
    if (out) *out = d;
}

bool hc_gnss_position(int ant, hd_pos_t *out, int max_age_ms, int *age_ms)
{
    (void)ant; (void)max_age_ms;
    if (age_ms) {
        *age_ms = -1;
    }
    if (out) {
        memset(out, 0, sizeof *out);
    }
    return false;      /* no receiver on the host */
}

int hc_gnss_seen_ids(int ant, char *out, size_t cap)
{
    (void)ant;
    if (!out || !cap) {
        return 0;
    }
    snprintf(out, cap, "02 57 x100, 01 30 x100");
    return (int)strlen(out);
}

void hc_gnss_ack_counters(int ant, uint32_t *ok, uint32_t *nak)
{
    (void)ant;
    if (ok) *ok = 0;
    if (nak) *nak = 0;
}
bool hc_gnss_wait_ack(int ant, uint32_t ok_before, uint32_t nak_before,
                      int timeout_ms, bool *nak, uint8_t *cls, uint8_t *id)
{
    (void)ok_before; (void)nak_before; (void)timeout_ms;
    if (ant < 0 || ant > 1) return false;
    if (nak) *nak = (t_hdsend_cls != 0x06);      /* only CFG is a known config class */
    if (cls) *cls = (uint8_t)t_hdsend_cls;
    if (id)  *id  = (uint8_t)t_hdsend_id;
    return true;
}

uint32_t hc_udp_tx_packets(void) { return 42; }
uint32_t hc_udp_tx_bytes(void) { return 12000; }
uint32_t hc_udp_cmd_count(void) { return 7; }
bool hc_udp_tlm_running(void) { return g_cfg.tlm_enabled; }
void hc_udp_notify_config_changed(void) { t_udp_notify++; }
void hc_udp_report_stacks(uint32_t w) { (void)w; }
esp_err_t hc_udp_start(void) { return ESP_OK; }

/* The Web server hangs off the radio, so hc_cmd has to start/stop it when a role
 * is armed or dropped by command. The stub counts the calls; a test cannot see a
 * listening socket, but it can see that the bookkeeping was done. */
static int s_web_starts, s_web_stops;
bool hc_web_running(void) { return s_web_starts > s_web_stops; }
esp_err_t hc_web_start(void) { s_web_starts++; return ESP_OK; }
void      hc_web_stop(void)  { if (hc_web_running()) { s_web_stops++; } }
void      hc_web_report_udp(bool r, int p) { (void)r; (void)p; }
static int s_ws_hz = 20;
void      hc_web_set_push_hz(int hz) { if (hz < 0) hz = 0; if (hz > 50) hz = 50; s_ws_hz = hz; }
int       hc_web_push_hz(void) { return s_ws_hz; }
int       web_stub_ws_hz(void) { return s_ws_hz; }
void      web_stub_ws_reset(void) { s_ws_hz = 20; }
int       web_stub_starts(void) { return s_web_starts; }
int       web_stub_stops(void)  { return s_web_stops; }
void      web_stub_reset(void)  { s_web_starts = s_web_stops = 0; }

/* The command layer must be testable with a fake radio whose live role can be
 * read back, otherwise 'WIFI MODE=...' could not be tested for reporting the
 * difference between what was asked for and what is actually running. */
static int s_wifi_running = HC_WIFI_OFF;

bool hc_wifi_connected(void) { return s_wifi_running == HC_WIFI_STA; }
bool hc_wifi_ready(void) { return s_wifi_running != HC_WIFI_OFF; }
bool hc_wifi_radio_up(void) { return s_wifi_running != HC_WIFI_OFF; }
int  hc_wifi_mode(void) { return s_wifi_running; }
const char *hc_wifi_ip(void)
{
    return (s_wifi_running == HC_WIFI_AP) ? "192.168.4.1" : "192.168.1.55";
}
int hc_wifi_rssi(void) { return (s_wifi_running == HC_WIFI_STA) ? -57 : 0; }
int hc_wifi_ap_client_count(void) { return (s_wifi_running == HC_WIFI_AP) ? 1 : 0; }
void hc_wifi_reconnect(void) { }

int hc_wifi_client_list(hc_wifi_client_t *out, int max)
{
    if (out == NULL || max <= 0 || s_wifi_running != HC_WIFI_AP) {
        return 0;
    }
    snprintf(out[0].ip, sizeof out[0].ip, "192.168.4.2");
    snprintf(out[0].mac, sizeof out[0].mac, "AA:BB:CC:DD:EE:02");
    out[0].rssi = -55;
    return 1;
}

bool hc_wifi_first_client(char *ip, size_t cap)
{
    if (ip == NULL || cap == 0) {
        return false;
    }
    if (s_wifi_running != HC_WIFI_AP) {
        ip[0] = '\0';
        return false;
    }
    snprintf(ip, cap, "192.168.4.2");
    return true;
}

void hc_wifi_status(hc_wifi_stat_t *st)
{
    if (st == NULL) {
        return;
    }
    memset(st, 0, sizeof *st);
    st->mode = s_wifi_running;
    st->sta_up = (s_wifi_running == HC_WIFI_STA);
    st->ap_up = (s_wifi_running == HC_WIFI_AP);
    st->rssi = hc_wifi_rssi();
    st->ap_clients = hc_wifi_ap_client_count();
    st->channel = (s_wifi_running == HC_WIFI_OFF) ? 0 : 6;
    snprintf(st->ip, sizeof st->ip, "%s", hc_wifi_ip());
    snprintf(st->mask, sizeof st->mask, "255.255.255.0");
    snprintf(st->gw, sizeof st->gw, "%s",
             (s_wifi_running == HC_WIFI_AP) ? "0.0.0.0" : "192.168.1.1");
    snprintf(st->mac, sizeof st->mac, "2C:30:33:11:22:33");
}

esp_err_t hc_wifi_set_mode(int mode)
{
    t_wifi_mode++;
    t_wifi_mode_last = mode;
    s_wifi_running = mode;
    return ESP_OK;
}

void hc_wifi_apply_config(void) { t_wifi_apply++; }

void hc_wifi_set_credentials(const char *ssid, const char *pass)
{
    (void)pass;
    t_wifi_creds++;
    if (ssid) {
        snprintf(t_last_ssid, sizeof t_last_ssid, "%s", ssid);
    }
}

esp_err_t hc_wifi_start(void)
{
    t_wifi_start++;
    s_wifi_running = (int)g_cfg.wifi_mode;
    return ESP_OK;
}

/* --- log ring (real one is host-tested by hc_log_test) --- */
#include "hc_log.h"
static uint32_t s_lseq;
esp_err_t hc_log_capture_init(int kb) { (void)kb; return ESP_OK; }
uint32_t  hc_log_seq(void) { return s_lseq; }
uint32_t  hc_log_dropped(void) { return 0; }
void      hc_log_capture_clear(void) { s_lseq = 0; }
void      hc_log_capture_write(const char *l, size_t n) { (void)l; (void)n; s_lseq++; }
size_t    hc_log_tail(uint32_t since, char *out, size_t cap, uint32_t *next)
{ (void)since; if (next) *next = s_lseq; if (cap) out[0] = 0; return 0; }

/* --- OTA (real behaviour is target-side; the command layer only formats) --- */
#include "hc_ota.h"
void hc_ota_report(char *out, size_t cap) { snprintf(out, cap, "slot=ota_0 boot=ota_0"); }
void hc_ota_boot_ok(void) { }

/* --- MAC identity (fixed fake MAC so NAME output is deterministic) --- */
#include "esp_mac.h"
esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    (void)type;
    mac[0] = 0x90; mac[1] = 0x50; mac[2] = 0x4A;
    mac[3] = 0x23; mac[4] = 0x9F; mac[5] = 0x12;
    return ESP_OK;
}

/* --- mag recorder flag (carrier side; the cmd layer only flips it) --- */
static bool s_mag_rec_stub;
void hc_udp_mag_rec(bool on) { s_mag_rec_stub = on; }
bool hc_udp_mag_rec_on(void) { return s_mag_rec_stub; }

esp_err_t hc_gnss_hw_reset(void) { return ESP_ERR_NOT_SUPPORTED; }
