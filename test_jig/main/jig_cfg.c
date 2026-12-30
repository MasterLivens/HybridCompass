/**
 * jig_cfg.c — NVS persistence for the test-jig controller.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "jig_cfg.h"

static const char *TAG = "jcfg";
#define NS "jig"

jig_cfg_t g_jcfg;

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        src = "";
    }
    snprintf(dst, cap, "%s", src);
}

void jig_cfg_sanitize(void)
{
    g_jcfg.wifi_ssid[sizeof g_jcfg.wifi_ssid - 1] = '\0';
    g_jcfg.wifi_pass[sizeof g_jcfg.wifi_pass - 1] = '\0';
    g_jcfg.compass_host[sizeof g_jcfg.compass_host - 1] = '\0';
    if (g_jcfg.steps_per_rev < 200u || g_jcfg.steps_per_rev > 200000u) {
        g_jcfg.steps_per_rev = 3200u;
    }
    if (!isfinite(g_jcfg.gear_ratio) || g_jcfg.gear_ratio < 0.01f ||
        g_jcfg.gear_ratio > 1000.0f) {
        g_jcfg.gear_ratio = 6.0f;      /* v5.x test jig: 20T:60T belt * 15T:30T bevel */
    }
    if (g_jcfg.move_rpm < 1u || g_jcfg.move_rpm > 3000u) {
        g_jcfg.move_rpm = 10u;
    }
}

void jig_cfg_set_defaults(void)
{
    memset(&g_jcfg, 0, sizeof g_jcfg);
    copy_str(g_jcfg.wifi_ssid, sizeof g_jcfg.wifi_ssid, CONFIG_JIG_WIFI_SSID);
    copy_str(g_jcfg.wifi_pass, sizeof g_jcfg.wifi_pass, CONFIG_JIG_WIFI_PASS);
    copy_str(g_jcfg.compass_host, sizeof g_jcfg.compass_host, CONFIG_JIG_COMPASS_HOST);
    g_jcfg.steps_per_rev = 3200u;      /* 1.8 deg motor, 16 microsteps */
    g_jcfg.gear_ratio    = 6.0f;   /* 20T:60T belt x 15T:30T bevel = 6:1 */
    g_jcfg.dir_invert    = false;
    g_jcfg.move_rpm      = 10u;
    g_jcfg.move_acc      = 50u;
}

esp_err_t jig_cfg_load(void)
{
    jig_cfg_set_defaults();
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READONLY, &h);
    if (e == ESP_OK) {
        size_t n = sizeof g_jcfg.wifi_ssid;
        (void)nvs_get_str(h, "ssid", g_jcfg.wifi_ssid, &n);
        n = sizeof g_jcfg.wifi_pass;
        (void)nvs_get_str(h, "pass", g_jcfg.wifi_pass, &n);
        n = sizeof g_jcfg.compass_host;
        (void)nvs_get_str(h, "chost", g_jcfg.compass_host, &n);

        uint32_t u = 0;
        if (nvs_get_u32(h, "steps", &u) == ESP_OK) { g_jcfg.steps_per_rev = u; }
        u = 0;
        if (nvs_get_u32(h, "ratio", &u) == ESP_OK) {
            memcpy(&g_jcfg.gear_ratio, &u, sizeof u);
        }
        u = 0;
        if (nvs_get_u32(h, "invert", &u) == ESP_OK) { g_jcfg.dir_invert = (u != 0); }
        u = 0;
        if (nvs_get_u32(h, "rpm", &u) == ESP_OK) { g_jcfg.move_rpm = (uint16_t)u; }
        u = 0;
        if (nvs_get_u32(h, "acc", &u) == ESP_OK) { g_jcfg.move_acc = (uint8_t)u; }
        nvs_close(h);
    }
    jig_cfg_sanitize();
    ESP_LOGI(TAG, "cfg: ssid='%s' compass='%s' steps=%lu ratio=%.4f invert=%d rpm=%u acc=%u",
             g_jcfg.wifi_ssid, g_jcfg.compass_host, (unsigned long)g_jcfg.steps_per_rev,
             (double)g_jcfg.gear_ratio, (int)g_jcfg.dir_invert,
             (unsigned)g_jcfg.move_rpm, (unsigned)g_jcfg.move_acc);
    return ESP_OK;
}

esp_err_t jig_cfg_save(void)
{
    jig_cfg_sanitize();
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e != ESP_OK) {
        return e;
    }
    nvs_set_str(h, "ssid", g_jcfg.wifi_ssid);
    nvs_set_str(h, "pass", g_jcfg.wifi_pass);
    nvs_set_str(h, "chost", g_jcfg.compass_host);
    nvs_set_u32(h, "steps", g_jcfg.steps_per_rev);
    uint32_t u;
    memcpy(&u, &g_jcfg.gear_ratio, sizeof u);
    nvs_set_u32(h, "ratio", u);
    nvs_set_u32(h, "invert", g_jcfg.dir_invert ? 1u : 0u);
    nvs_set_u32(h, "rpm", g_jcfg.move_rpm);
    nvs_set_u32(h, "acc", g_jcfg.move_acc);
    e = nvs_commit(h);
    nvs_close(h);
    return e;
}
