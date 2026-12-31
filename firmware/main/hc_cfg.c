/**
 * hc_cfg.c — NVS persistence for the user parameters.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_mac.h"
#include "sdkconfig.h"

#include "hc_cfg.h"
#include "hc_types.h"

static const char *TAG = "cfg";
static const char *NS = "hcnav";

hc_cfg_t g_cfg;

static esp_err_t put_f32(nvs_handle_t h, const char *k, float v)
{
    uint32_t b;
    memcpy(&b, &v, sizeof b);
    return nvs_set_u32(h, k, b);
}

static esp_err_t get_f32(nvs_handle_t h, const char *k, float *v)
{
    uint32_t b;
    const esp_err_t e = nvs_get_u32(h, k, &b);
    if (e == ESP_OK) {
        memcpy(v, &b, sizeof b);
    }
    return e;
}

void hc_cfg_set_defaults(void)
{
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.baseline_m = (float)CONFIG_HC_BASELINE_MM / 1000.0f;
    g_cfg.heading_offset_deg = (float)CONFIG_HC_HEADING_OFFSET_TENTHS / 10.0f;
    g_cfg.mount_roll_deg  = (float)CONFIG_HC_MOUNT_ROLL_TENTHS  / 10.0f;
    g_cfg.mag_yaw_deg     = (float)CONFIG_HC_MAG_YAW_TENTHS     / 10.0f;
    g_cfg.mount_pitch_deg = (float)CONFIG_HC_MOUNT_PITCH_TENTHS / 10.0f;
    g_cfg.declination_deg = (float)CONFIG_HC_MAG_DECLINATION_TENTHS / 10.0f;
    g_cfg.declination_set = (CONFIG_HC_MAG_DECLINATION_TENTHS != 0);
    if (!g_cfg.declination_set) {
        ESP_LOGW(TAG, "declination UNSET (HC_MAG_DECLINATION_TENTHS=0): true heading and "
                      "$HEHDT stay suppressed; set it (0.1 deg units) to enable them");
    }
    g_cfg.mag_offset[0] = g_cfg.mag_offset[1] = g_cfg.mag_offset[2] = 0.0f;
    g_cfg.mag_scale[0] = g_cfg.mag_scale[1] = g_cfg.mag_scale[2] = 1.0f;
    memset(g_cfg.mag_mat, 0, sizeof g_cfg.mag_mat);
    for (int i = 0; i < 3; i++) {
        g_cfg.mag_mat[i][i] = 1.0f;
    }
    g_cfg.mag_mat_set = true;
    g_cfg.mag_calibrated = false;
    g_cfg.mag_field_nominal_uT = 45.0f;
    g_cfg.tlm_port    = CONFIG_HC_UDP_TLM_PORT;
    g_cfg.cmd_port    = CONFIG_HC_UDP_CMD_PORT;
    g_cfg.web_port    = CONFIG_HC_WEB_PORT;
    g_cfg.tlm_rate_hz = CONFIG_HC_UDP_TLM_RATE_HZ;
    g_cfg.ws_push_hz  = 20;
    g_cfg.wifi_mode = HC_WIFI_OFF;
#ifdef CONFIG_HC_ENABLE_WIFI
    /* Power-on role when NVS holds nothing. Station is the default: it is what the
     * device actually does on a bench and on a boat (join the site network, then
     * reachable by IP / Web / UDP). Soft-AP is the fallback for a device whose
     * credentials are not known yet - reachable at 192.168.4.1 with no router - and
     * it needs reduced TX power, because a continuous beacon browns out a
     * USB-powered board where a bursty station does not.
     * For RF-clean / power-limited runs choose HC_WIFI_BOOT_MODE_OFF and the radio
     * never comes up by itself. */
#if CONFIG_HC_WIFI_BOOT_MODE_AP
    g_cfg.wifi_mode = HC_WIFI_AP;
#elif CONFIG_HC_WIFI_BOOT_MODE_STA
    g_cfg.wifi_mode = HC_WIFI_STA;
#endif
    strncpy(g_cfg.wifi_ssid, CONFIG_HC_WIFI_SSID,     sizeof g_cfg.wifi_ssid - 1);
    strncpy(g_cfg.wifi_pass, CONFIG_HC_WIFI_PASSPHRASE, sizeof g_cfg.wifi_pass - 1);
    strncpy(g_cfg.static_ip, CONFIG_HC_WIFI_STATIC_IP,  sizeof g_cfg.static_ip - 1);
    strncpy(g_cfg.ap_ssid,   CONFIG_HC_AP_SSID,         sizeof g_cfg.ap_ssid - 1);
    strncpy(g_cfg.ap_pass,   CONFIG_HC_AP_PASSPHRASE,   sizeof g_cfg.ap_pass - 1);
    g_cfg.ap_channel   = CONFIG_HC_AP_CHANNEL;
    g_cfg.max_tx_power = CONFIG_HC_WIFI_MAX_TX_POWER;
    g_cfg.radio_boot_tries = 0;
    strncpy(g_cfg.tlm_host,  CONFIG_HC_UDP_TLM_HOST,    sizeof g_cfg.tlm_host - 1);
    g_cfg.tlm_enabled = CONFIG_HC_UDP_TLM_ENABLE;
    g_cfg.web_enabled = CONFIG_HC_WEB_ENABLE;
#endif
    g_cfg.n2k_src_addr = CONFIG_HC_N2K_SRC_ADDR;
    g_cfg.nmea0183_baud = CONFIG_HC_NMEA0183_BAUD;
    g_cfg.cal_running = false;
    g_cfg.cal_n = 0;
}

void hc_cfg_mac_str(char *out, size_t cap)
{
    uint8_t mac[6] = { 0 };
    (void)esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void hc_cfg_mdns_host(char *out, size_t cap)
{
    if (g_cfg.mdns_host[0] != '\0') {
        snprintf(out, cap, "%s", g_cfg.mdns_host);
        return;
    }
    uint8_t mac[6] = { 0 };
    (void)esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, cap, "%s-%02x%02x", CONFIG_HC_MDNS_HOSTNAME, mac[4], mac[5]);
}

esp_err_t hc_cfg_load(void)
{
    hc_cfg_set_defaults();

    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS truncated — erasing and retrying");
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed (%s) — running with compile-time defaults",
                 esp_err_to_name(e));
        return e;
    }

    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGW(TAG, "no stored configuration yet — defaults in use");
        return ESP_OK;
    }

    /* Network settings only exist once somebody used the command interface, so
     * every read here is optional and leaves the compile-time default alone. */
    {
        size_t n;
        n = sizeof g_cfg.wifi_ssid;  nvs_get_str(h, "ssid",   g_cfg.wifi_ssid, &n);
        n = sizeof g_cfg.wifi_pass;  nvs_get_str(h, "wpass",  g_cfg.wifi_pass, &n);
        n = sizeof g_cfg.static_ip;  nvs_get_str(h, "sip",    g_cfg.static_ip, &n);
        n = sizeof g_cfg.ap_ssid;    nvs_get_str(h, "apssid", g_cfg.ap_ssid,   &n);
        n = sizeof g_cfg.ap_pass;    nvs_get_str(h, "appass", g_cfg.ap_pass,   &n);
        n = sizeof g_cfg.tlm_host;   nvs_get_str(h, "udph",   g_cfg.tlm_host,  &n);
        n = sizeof g_cfg.dev_name;   nvs_get_str(h, "dname",  g_cfg.dev_name,  &n);
        n = sizeof g_cfg.mdns_host;  nvs_get_str(h, "mhost",  g_cfg.mdns_host, &n);
        uint32_t v = 0;
        if (nvs_get_u32(h, "udpp", &v) == ESP_OK) { g_cfg.tlm_port = (uint16_t)v; }
        v = 0;
        if (nvs_get_u32(h, "cmdp", &v) == ESP_OK) { g_cfg.cmd_port = (uint16_t)v; }
        v = 0;
        if (nvs_get_u32(h, "webp", &v) == ESP_OK) { g_cfg.web_port = (uint16_t)v; }
        v = 0;
        if (nvs_get_u32(h, "udpr", &v) == ESP_OK) { g_cfg.tlm_rate_hz = (uint8_t)v; }
        v = 0;
        if (nvs_get_u32(h, "wshz", &v) == ESP_OK && v <= 50u) {
            g_cfg.ws_push_hz = (uint8_t)v;
        }
        v = 0;
        if (nvs_get_u32(h, "udpe", &v) == ESP_OK) { g_cfg.tlm_enabled = (v != 0); }
        v = 0;
        if (nvs_get_u32(h, "wmd", &v) == ESP_OK) { g_cfg.wifi_mode = (uint8_t)v; }
        v = 0;
        if (nvs_get_u32(h, "apch", &v) == ESP_OK) { g_cfg.ap_channel = (uint8_t)v; }
        v = 0;
        if (nvs_get_u32(h, "wtxp", &v) == ESP_OK) { g_cfg.max_tx_power = (uint8_t)v; }
        v = 0;
        if (nvs_get_u32(h, "wtri", &v) == ESP_OK) { g_cfg.radio_boot_tries = (uint8_t)v; }
    }

    uint32_t u;
    get_f32(h, "bl",  &g_cfg.baseline_m);
    get_f32(h, "hofs", &g_cfg.heading_offset_deg);
    get_f32(h, "mroff", &g_cfg.mount_roll_deg);
    get_f32(h, "mpoff", &g_cfg.mount_pitch_deg);
    get_f32(h, "myaw", &g_cfg.mag_yaw_deg);
    if (get_f32(h, "dec", &g_cfg.declination_deg) == ESP_OK) {
        g_cfg.declination_set = true;
    }
    get_f32(h, "mogx", &g_cfg.mag_offset[0]);
    get_f32(h, "mogy", &g_cfg.mag_offset[1]);
    get_f32(h, "mogz", &g_cfg.mag_offset[2]);
    get_f32(h, "mscx", &g_cfg.mag_scale[0]);
    get_f32(h, "mscy", &g_cfg.mag_scale[1]);
    get_f32(h, "mscz", &g_cfg.mag_scale[2]);
    get_f32(h, "mfield", &g_cfg.mag_field_nominal_uT);
    {
        /* Full 3x3 matrix if present; old firmware stored only offset+diag
         * scale, in which case the matrix is rebuilt from that diagonal. */
        float m[3][3];
        bool have_mat = true;
        for (int r = 0; r < 3 && have_mat; r++) {
            for (int c = 0; c < 3; c++) {
                char key[8];
                snprintf(key, sizeof key, "mm%d%d", r, c);
                if (get_f32(h, key, &m[r][c]) != ESP_OK || !isfinite(m[r][c])) {
                    have_mat = false;
                    break;
                }
            }
        }
        if (have_mat) {
            memcpy(g_cfg.mag_mat, m, sizeof m);
        } else {
            memset(g_cfg.mag_mat, 0, sizeof g_cfg.mag_mat);
            for (int i = 0; i < 3; i++) {
                g_cfg.mag_mat[i][i] = g_cfg.mag_scale[i];
            }
        }
        g_cfg.mag_mat_set = true;
    }
    if (nvs_get_u32(h, "mcal", &u) == ESP_OK && u == 1) {
        g_cfg.mag_calibrated = true;
    }
    if (nvs_get_u32(h, "n2ksa", &u) == ESP_OK && u >= 1 && u <= 253) {
        g_cfg.n2k_src_addr = (uint8_t)u;
    }
    if (nvs_get_u32(h, "nmbd", &u) == ESP_OK && u >= 1200 && u <= 115200) {
        g_cfg.nmea0183_baud = u;   /* u32 in NVS: no narrowing, see the struct */
    }
    nvs_close(h);

    hc_cfg_sanitize();
    /* A mount offset beyond +-30 deg means somebody typed the wrong sign or the
     * board is not bolted down at all; better to ignore it than to trust it. */
    ESP_LOGI(TAG, "cfg: L=%.3f m  h_offset=%.2f deg  mag_yaw=%.1f deg  "
                  "mount roll/pitch=%+.1f/%+.1f deg  dec=%.2f deg (%s)  magcal=%s",
             (double)g_cfg.baseline_m, (double)g_cfg.heading_offset_deg,
             (double)g_cfg.mag_yaw_deg,
             (double)g_cfg.mount_roll_deg, (double)g_cfg.mount_pitch_deg,
             (double)g_cfg.declination_deg, g_cfg.declination_set ? "set" : "UNSET",
             g_cfg.mag_calibrated ? "yes" : "no");
    if (g_cfg.mount_pitch_deg || g_cfg.mount_roll_deg) {
        ESP_LOGI(TAG, "note: the IMU board is mounted %.1f/%.1f deg off the antenna baseline "
                      "plane; magnetic tilt compensation and the pitch window use the "
                      "corrected attitude",
                 (double)g_cfg.mount_roll_deg, (double)g_cfg.mount_pitch_deg);
    }
    return ESP_OK;
}

esp_err_t hc_cfg_save(void)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e != ESP_OK) {
        return e;
    }
    put_f32(h, "bl",   g_cfg.baseline_m);
    put_f32(h, "hofs",  g_cfg.heading_offset_deg);
    put_f32(h, "mroff", g_cfg.mount_roll_deg);
    put_f32(h, "mpoff", g_cfg.mount_pitch_deg);
    put_f32(h, "myaw",  g_cfg.mag_yaw_deg);
    put_f32(h, "dec",  g_cfg.declination_deg);
    nvs_set_str(h, "ssid",   g_cfg.wifi_ssid);
    nvs_set_str(h, "wpass",  g_cfg.wifi_pass);
    nvs_set_str(h, "sip",    g_cfg.static_ip);
    nvs_set_str(h, "apssid", g_cfg.ap_ssid);
    nvs_set_str(h, "appass", g_cfg.ap_pass);
    nvs_set_str(h, "udph",   g_cfg.tlm_host);
    nvs_set_str(h, "dname",  g_cfg.dev_name);
    nvs_set_str(h, "mhost",  g_cfg.mdns_host);
    nvs_set_u32(h, "udpp",  g_cfg.tlm_port);
    nvs_set_u32(h, "cmdp",  g_cfg.cmd_port);
    nvs_set_u32(h, "webp",  g_cfg.web_port);
    nvs_set_u32(h, "udpr",  g_cfg.tlm_rate_hz);
    nvs_set_u32(h, "wshz",  g_cfg.ws_push_hz);
    nvs_set_u32(h, "udpe",  g_cfg.tlm_enabled ? 1u : 0u);
    nvs_set_u32(h, "wmd",   g_cfg.wifi_mode);
    nvs_set_u32(h, "apch",  g_cfg.ap_channel);
    nvs_set_u32(h, "wtxp",  g_cfg.max_tx_power);
    nvs_set_u32(h, "wtri",  g_cfg.radio_boot_tries);
    put_f32(h, "mogx", g_cfg.mag_offset[0]);
    put_f32(h, "mogy", g_cfg.mag_offset[1]);
    put_f32(h, "mogz", g_cfg.mag_offset[2]);
    put_f32(h, "mscx", g_cfg.mag_scale[0]);
    put_f32(h, "mscy", g_cfg.mag_scale[1]);
    put_f32(h, "mscz", g_cfg.mag_scale[2]);
    put_f32(h, "mfield", g_cfg.mag_field_nominal_uT);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            char key[8];
            snprintf(key, sizeof key, "mm%d%d", r, c);
            put_f32(h, key, g_cfg.mag_mat[r][c]);
        }
    }
    nvs_set_u32(h, "mcal", g_cfg.mag_calibrated ? 1 : 0);
    nvs_set_u32(h, "n2ksa", g_cfg.n2k_src_addr);
    nvs_set_u32(h, "nmbd", g_cfg.nmea0183_baud);
    e = nvs_commit(h);
    nvs_close(h);
    return e;
}

/* ------------------------------------------------------- magnetometer cal */
void hc_magcal_begin(void)
{
    g_cfg.cal_running = true;
    g_cfg.cal_n = 0;
    for (int i = 0; i < 3; i++) {
        g_cfg.cal_min[i] = 1e9f;
        g_cfg.cal_max[i] = -1e9f;
    }
    ESP_LOGI(TAG, "3-D magnetometer calibration started - rotate the sensor slowly through "
                  "all attitudes for >= 60 s (roll, pitch, yaw), keeping it away from steel "
                  "and the dev-board power supply; long-press BOOT again to store");
}

void hc_magcal_extend(const float mag[3])
{
    if (!g_cfg.cal_running) {
        return;
    }
    for (int i = 0; i < 3; i++) {
        if (mag[i] < g_cfg.cal_min[i]) { g_cfg.cal_min[i] = mag[i]; }
        if (mag[i] > g_cfg.cal_max[i]) { g_cfg.cal_max[i] = mag[i]; }
    }
    g_cfg.cal_n++;
    if ((g_cfg.cal_n % 500u) == 0u) {
        ESP_LOGI(TAG, "mag cal: n=%lu span=(%.1f, %.1f, %.1f) uT extremes=(%.1f/%.1f, %.1f/%.1f, %.1f/%.1f)",
                 (unsigned long)g_cfg.cal_n,
                 (double)(g_cfg.cal_max[0] - g_cfg.cal_min[0]),
                 (double)(g_cfg.cal_max[1] - g_cfg.cal_min[1]),
                 (double)(g_cfg.cal_max[2] - g_cfg.cal_min[2]),
                 (double)g_cfg.cal_min[0], (double)g_cfg.cal_max[0],
                 (double)g_cfg.cal_min[1], (double)g_cfg.cal_max[1],
                 (double)g_cfg.cal_min[2], (double)g_cfg.cal_max[2]);
    }
}

bool hc_magcal_finish(void)
{
    if (!g_cfg.cal_running) {
        return false;
    }
    g_cfg.cal_running = false;

    float span_sum = 0.0f;
    for (int i = 0; i < 3; i++) {
        const float span = g_cfg.cal_max[i] - g_cfg.cal_min[i];
        if (span < 1.0f) {
            ESP_LOGE(TAG, "calibration axis %d span too small (%.1f) — repeat the "
                          "rotation, calibration rejected", i, (double)span);
            return false;
        }
        g_cfg.mag_offset[i] = 0.5f * (g_cfg.cal_max[i] + g_cfg.cal_min[i]);
        g_cfg.mag_scale[i]  = span;
        span_sum += span;
    }
    /* normalise so the mean scale is unity: preserves the field magnitude */
    const float mean = span_sum / 3.0f;
    for (int i = 0; i < 3; i++) {
        g_cfg.mag_scale[i] = mean / g_cfg.mag_scale[i];
    }
    /* nominal horizontal field from the calibrated sample centre */
    float r = 0.0f;
    for (int i = 0; i < 3; i++) {
        r += g_cfg.mag_offset[i] * g_cfg.mag_offset[i];
    }
    g_cfg.mag_field_nominal_uT = sqrtf(r);
    /* Live min/max calibration has no cross-axis terms: keep the transform
     * diagonal so old behaviour is preserved until an offline 3-D fit loads a
     * full matrix. */
    memset(g_cfg.mag_mat, 0, sizeof g_cfg.mag_mat);
    for (int i = 0; i < 3; i++) {
        g_cfg.mag_mat[i][i] = g_cfg.mag_scale[i];
    }
    g_cfg.mag_mat_set = true;
    g_cfg.mag_calibrated = true;
    hc_cfg_save();
    ESP_LOGI(TAG, "calibration stored: off=(%.1f, %.1f, %.1f) uT  "
                  "scale=(%.3f, %.3f, %.3f)  |M|=%.1f uT",
             (double)g_cfg.mag_offset[0], (double)g_cfg.mag_offset[1],
             (double)g_cfg.mag_offset[2], (double)g_cfg.mag_scale[0],
             (double)g_cfg.mag_scale[1], (double)g_cfg.mag_scale[2],
             (double)g_cfg.mag_field_nominal_uT);
    return true;
}

/* Every value that can arrive from a socket must be clamped: a typo in
 * 'SET L=730000' would otherwise hand a 730 km baseline to the mod-1 search. */
int hc_cfg_wifi_role(void)
{
    if (g_cfg.wifi_silenced) {
        return HC_WIFI_OFF;
    }
    return (int)g_cfg.wifi_mode;
}

void hc_cfg_sanitize(void)
{
    /* A corrupt NVS byte here would take the RS-422 port out of step with
     * whatever plotter is on the other end, so it gets a legal default. */
    /* Both ends of the range, now that the field is wide enough to hold 115200:
     * a corrupt byte must not leave the RS-422 port out of step with the plotter. */
    if (g_cfg.nmea0183_baud < 1200u || g_cfg.nmea0183_baud > 115200u) {
        g_cfg.nmea0183_baud = CONFIG_HC_NMEA0183_BAUD;
    }
    if (!isfinite(g_cfg.baseline_m) || g_cfg.baseline_m < 0.02f || g_cfg.baseline_m > 2.0f) {
        g_cfg.baseline_m = (float)CONFIG_HC_BASELINE_MM / 1000.0f;
    }
    if (!isfinite(g_cfg.heading_offset_deg)) {
        g_cfg.heading_offset_deg = 0.0f;
    } else {
        g_cfg.heading_offset_deg = hc_wrap360f(g_cfg.heading_offset_deg);
    }
    if (!isfinite(g_cfg.mag_yaw_deg)) {
        g_cfg.mag_yaw_deg = 0.0f;
    } else {
        g_cfg.mag_yaw_deg = hc_wrap360f(g_cfg.mag_yaw_deg);
    }
    if (!isfinite(g_cfg.mount_roll_deg)  || fabsf(g_cfg.mount_roll_deg)  > 30.0f) {
        g_cfg.mount_roll_deg = 0.0f;
    }
    if (!isfinite(g_cfg.mount_pitch_deg) || fabsf(g_cfg.mount_pitch_deg) > 30.0f) {
        g_cfg.mount_pitch_deg = 0.0f;
    }
    if (!isfinite(g_cfg.declination_deg) || fabsf(g_cfg.declination_deg) > 180.0f) {
        g_cfg.declination_deg = 0.0f;
        g_cfg.declination_set = false;
    }
    {
        bool ok = isfinite(g_cfg.mag_field_nominal_uT) &&
                  g_cfg.mag_field_nominal_uT > 5.0f &&
                  g_cfg.mag_field_nominal_uT < 120.0f;
        for (int i = 0; i < 3; i++) {
            ok = ok && isfinite(g_cfg.mag_scale[i]) &&
                 g_cfg.mag_scale[i] > 0.2f && g_cfg.mag_scale[i] < 5.0f;
        }
        if (!ok) {
            g_cfg.mag_field_nominal_uT = 45.0f;
            for (int i = 0; i < 3; i++) {
                g_cfg.mag_scale[i] = 1.0f;
            }
        }
        if (g_cfg.mag_mat_set) {
            bool mok = true;
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) {
                    if (!isfinite(g_cfg.mag_mat[r][c]) ||
                        fabsf(g_cfg.mag_mat[r][c]) > 5.0f) {
                        mok = false;
                    }
                }
            }
            if (!mok) {
                memset(g_cfg.mag_mat, 0, sizeof g_cfg.mag_mat);
                for (int i = 0; i < 3; i++) {
                    g_cfg.mag_mat[i][i] = g_cfg.mag_scale[i];
                }
            }
        }
    }
    if (g_cfg.tlm_port == 0) { g_cfg.tlm_port = CONFIG_HC_UDP_TLM_PORT; }
    if (g_cfg.web_port == 0) { g_cfg.web_port = CONFIG_HC_WEB_PORT; }
    if (g_cfg.tlm_rate_hz > 20) { g_cfg.tlm_rate_hz = 20; }
    if (g_cfg.ws_push_hz > 50) { g_cfg.ws_push_hz = 20; }
    /* strncpy does not guarantee termination when the source is exactly the field
     * length; close the strings before anything prints or compares them. */
    g_cfg.wifi_ssid[sizeof g_cfg.wifi_ssid - 1] = '\0';
    if (g_cfg.web_port == g_cfg.cmd_port) {
        /* One port cannot be both an HTTP listener and a UDP command socket -
         * the collision is always a typo, and fixing it silently beats a socket
         * that fails to bind at boot. */
        g_cfg.cmd_port = (uint16_t)(g_cfg.web_port + 1u);
    }
    g_cfg.wifi_pass[sizeof g_cfg.wifi_pass - 1] = '\0';
    g_cfg.ap_ssid[sizeof g_cfg.ap_ssid - 1]     = '\0';
    g_cfg.ap_pass[sizeof g_cfg.ap_pass - 1]     = '\0';
    g_cfg.tlm_host[sizeof g_cfg.tlm_host - 1]   = '\0';
    g_cfg.static_ip[sizeof g_cfg.static_ip - 1] = '\0';
    if (g_cfg.wifi_mode > HC_WIFI_AP) {
        g_cfg.wifi_mode = HC_WIFI_OFF;
    }
    if (g_cfg.ap_channel < 1u || g_cfg.ap_channel > 13u) {
        g_cfg.ap_channel = CONFIG_HC_AP_CHANNEL;
    }
    if (g_cfg.max_tx_power > 84u) {
        g_cfg.max_tx_power = 0u;          /* 0 = leave the driver default alone */
    }
    if (g_cfg.ap_pass[0] != '\0' && strlen(g_cfg.ap_pass) < 8u) {
        /* WPA2 needs >= 8 characters. hc_cmd refuses such a value outright; this
         * path only sees garbage from NVS, and the honest fallback is an open AP
         * that hc_wifi logs loudly rather than an AP that fails to start. */
        g_cfg.ap_pass[0] = '\0';
    }
}
