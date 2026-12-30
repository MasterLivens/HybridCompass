/**
 * jig_wifi.c — STA (LivensOffice2 etc.) + fallback AP for the test jig.
 */
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_wifi.h"

static const char *TAG = "wifi";

static bool s_started;
static bool s_sta_got_ip;
static char s_sta_ip[16] = "0.0.0.0";
static char s_ssid[33];
static esp_timer_handle_t s_retry;
static int s_retry_s;

static void schedule_retry(int seconds);
static void retry_cb(void *arg)
{
    (void)arg;
    if (!s_started || g_jcfg.wifi_ssid[0] == '\0') {
        return;
    }
    const esp_err_t e = esp_wifi_connect();
    if (e != ESP_OK) {
        s_retry_s = (s_retry_s < 2) ? 2 : (s_retry_s * 2 > 30 ? 30 : s_retry_s * 2);
        ESP_LOGW(TAG, "esp_wifi_connect failed: %s - retrying in %d s",
                 esp_err_to_name(e), s_retry_s);
        schedule_retry(s_retry_s);
    } else {
        s_retry_s = 0;
    }
}

static void schedule_retry(int seconds)
{
    if (!s_retry) {
        const esp_timer_create_args_t ta = { .callback = retry_cb, .name = "wifi_retry" };
        if (esp_timer_create(&ta, &s_retry) != ESP_OK) {
            s_retry = NULL;
            return;
        }
    }
    esp_timer_stop(s_retry);
    esp_timer_start_once(s_retry, (uint64_t)seconds * 1000000ULL);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_STA_START) {
        if (g_jcfg.wifi_ssid[0]) {
            if (esp_wifi_connect() != ESP_OK) {
                schedule_retry(2);
            }
        }
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        s_sta_got_ip = false;
        snprintf(s_sta_ip, sizeof s_sta_ip, "0.0.0.0");
        ESP_LOGW(TAG, "STA disconnected (reason=%d) - retrying", d ? (int)d->reason : -1);
        if (g_jcfg.wifi_ssid[0]) {
            schedule_retry(3);
        }
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *a = data;
        ESP_LOGI(TAG, "client joined soft-AP: %02x:%02x:%02x:%02x:%02x:%02x",
                 a->mac[0], a->mac[1], a->mac[2], a->mac[3], a->mac[4], a->mac[5]);
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        snprintf(s_sta_ip, sizeof s_sta_ip, IPSTR, IP2STR(&ev->ip_info.ip));
        s_sta_got_ip = true;
        s_retry_s = 0;
        ESP_LOGI(TAG, "STA connected to '%s', IP " IPSTR " -> http://%s/",
                 g_jcfg.wifi_ssid, IP2STR(&ev->ip_info.ip), s_sta_ip);
    }
}

static void copy_wifi_field(uint8_t *dst, size_t cap, const char *src)
{
    if (!cap) return;
    memset(dst, 0, cap);
    if (src) {
        const size_t n = strlen(src);
        memcpy(dst, src, (n < cap - 1) ? n : (cap - 1));
    }
}

static void fill_sta_config(wifi_config_t *c)
{
    memset(c, 0, sizeof *c);
    copy_wifi_field(c->sta.ssid, sizeof c->sta.ssid, g_jcfg.wifi_ssid);
    copy_wifi_field(c->sta.password, sizeof c->sta.password, g_jcfg.wifi_pass);
    c->sta.threshold.authmode = g_jcfg.wifi_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    c->sta.pmf_cfg.capable = true;
}

esp_err_t jig_wifi_init(void)
{
    if (s_started) {
        return ESP_OK;
    }
    snprintf(s_ssid, sizeof s_ssid, "%s", g_jcfg.wifi_ssid);

    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return e;
    }
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return e;
    }
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    esp_netif_t *ap  = esp_netif_create_default_wifi_ap();
    if (!sta || !ap) {
        return ESP_FAIL;
    }

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&ic);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(e));
        return e;
    }
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL);

    wifi_config_t apc;
    memset(&apc, 0, sizeof apc);
    copy_wifi_field(apc.ap.ssid, sizeof apc.ap.ssid, CONFIG_JIG_AP_SSID);
    apc.ap.ssid_len = (uint8_t)strlen((const char *)apc.ap.ssid);
    copy_wifi_field(apc.ap.password, sizeof apc.ap.password, CONFIG_JIG_AP_PASS);
    apc.ap.channel = 1;
    apc.ap.max_connection = 4;
    apc.ap.authmode = CONFIG_JIG_AP_PASS[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    e = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (e == ESP_OK) {
        e = esp_wifi_set_config(WIFI_IF_AP, &apc);
    }
    if (e == ESP_OK && g_jcfg.wifi_ssid[0]) {
        wifi_config_t stac;
        fill_sta_config(&stac);
        e = esp_wifi_set_config(WIFI_IF_STA, &stac);
    }
    if (e == ESP_OK) {
        e = esp_wifi_set_ps(WIFI_PS_NONE);  /* keep Web/latency smooth on bench */
    }
    if (e == ESP_OK) {
        e = esp_wifi_start();
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(e));
        return e;
    }
    s_started = true;
    ESP_LOGI(TAG, "soft-AP '%s' on http://192.168.4.1/ (pass %s)",
             CONFIG_JIG_AP_SSID, CONFIG_JIG_AP_PASS[0] ? "set" : "open");
    if (g_jcfg.wifi_ssid[0]) {
        ESP_LOGI(TAG, "STA joining '%s' ...", g_jcfg.wifi_ssid);
    } else {
        ESP_LOGW(TAG, "no STA SSID configured - use soft-AP Web to set WIFI SSID=... PASS=...");
    }
    return ESP_OK;
}

void jig_wifi_apply_config(void)
{
    if (!s_started) {
        return;
    }
    snprintf(s_ssid, sizeof s_ssid, "%s", g_jcfg.wifi_ssid);
    esp_wifi_disconnect();
    s_sta_got_ip = false;
    snprintf(s_sta_ip, sizeof s_sta_ip, "0.0.0.0");
    if (g_jcfg.wifi_ssid[0] == '\0') {
        ESP_LOGW(TAG, "STA SSID cleared - station idle, soft-AP stays up");
        return;
    }
    wifi_config_t stac;
    fill_sta_config(&stac);
    const esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &stac);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_config(STA) failed: %s", esp_err_to_name(e));
        return;
    }
    ESP_LOGI(TAG, "STA config applied: '%s' - connecting", g_jcfg.wifi_ssid);
    retry_cb(NULL);
}

void jig_wifi_status(jig_wifi_status_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->sta_connected = s_started && s_sta_got_ip;
    snprintf(out->sta_ip, sizeof out->sta_ip, "%s", s_sta_ip);
    snprintf(out->ssid, sizeof out->ssid, "%s", s_ssid[0] ? s_ssid : g_jcfg.wifi_ssid);
    snprintf(out->ap_ssid, sizeof out->ap_ssid, "%s", CONFIG_JIG_AP_SSID);
    snprintf(out->ap_ip, sizeof out->ap_ip, "192.168.4.1");
    out->rssi = 0;
    if (out->sta_connected) {
        wifi_ap_record_t rec;
        if (esp_wifi_sta_get_ap_info(&rec) == ESP_OK) {
            out->rssi = rec.rssi;
        }
    }
}
