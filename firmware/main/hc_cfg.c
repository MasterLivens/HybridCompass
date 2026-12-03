/**
 * hc_cfg.c — NVS persistence for the user parameters.
 */
#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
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
    g_cfg.mag_calibrated = false;
    g_cfg.mag_field_nominal_uT = 45.0f;
    g_cfg.n2k_src_addr = CONFIG_HC_N2K_SRC_ADDR;
    g_cfg.nmea0183_baud = CONFIG_HC_NMEA0183_BAUD;
    g_cfg.cal_running = false;
    g_cfg.cal_n = 0;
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
    if (nvs_get_u32(h, "mcal", &u) == ESP_OK && u == 1) {
        g_cfg.mag_calibrated = true;
    }
    if (nvs_get_u32(h, "n2ksa", &u) == ESP_OK && u >= 1 && u <= 253) {
        g_cfg.n2k_src_addr = (uint8_t)u;
    }
    if (nvs_get_u32(h, "nmbd", &u) == ESP_OK && u >= 1200 && u <= 115200) {
        g_cfg.nmea0183_baud = (uint16_t)u;
    }
    nvs_close(h);

    if (!isfinite(g_cfg.baseline_m) || g_cfg.baseline_m < 0.05f) {
        g_cfg.baseline_m = (float)CONFIG_HC_BASELINE_MM / 1000.0f;
    }
    /* A mount offset beyond +-30 deg means somebody typed the wrong sign or the
     * board is not bolted down at all; better to ignore it than to trust it. */
    if (!isfinite(g_cfg.mount_roll_deg)  || fabsf(g_cfg.mount_roll_deg)  > 30.0f) {
        g_cfg.mount_roll_deg = 0.0f;
    }
    if (!isfinite(g_cfg.heading_offset_deg) || fabsf(g_cfg.heading_offset_deg) > 360.0f) {
        g_cfg.heading_offset_deg = 0.0f;
    }
    if (!isfinite(g_cfg.mag_yaw_deg) || fabsf(g_cfg.mag_yaw_deg) > 360.0f) {
        g_cfg.mag_yaw_deg = 0.0f;
    }
    if (!isfinite(g_cfg.mount_pitch_deg) || fabsf(g_cfg.mount_pitch_deg) > 30.0f) {
        g_cfg.mount_pitch_deg = 0.0f;
    }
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
    put_f32(h, "mogx", g_cfg.mag_offset[0]);
    put_f32(h, "mogy", g_cfg.mag_offset[1]);
    put_f32(h, "mogz", g_cfg.mag_offset[2]);
    put_f32(h, "mscx", g_cfg.mag_scale[0]);
    put_f32(h, "mscy", g_cfg.mag_scale[1]);
    put_f32(h, "mscz", g_cfg.mag_scale[2]);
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
