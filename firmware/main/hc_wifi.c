/**
 * hc_wifi.c — Wi-Fi station, kept deliberately small.
 *
 * The whole thing is optional at the call site (CONFIG_HC_ENABLE_WIFI): the
 * 500 mA bench budget in SPEC §2.3 means Wi-Fi must never come up by itself on an
 * unpowered LDO, and an extra 2.4 GHz transmitter 30 cm from a GNSS LNA is a
 * variable we do not want during RTK bring-up. The module still compiles when the
 * option is off, so hc_cmd/hc_udp link the same way in every configuration.
 */
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "hc_cfg.h"
#include "hc_types.h"
#include "hc_wifi.h"

/* Everything below touches the radio driver. With CONFIG_HC_ENABLE_WIFI=n that
 * driver is not linked at all, so the module degrades into no-ops that report
 * the real reason instead of pretending to connect. The credentials still land
 * in g_cfg (and therefore in NVS), so 'WIFI SSID=...' behaves the same in every
 * build. */
#if CONFIG_HC_ENABLE_WIFI

static const char *TAG = "wifi";

#define BIT_CONNECTED   BIT0
#define BIT_GOT_IP      BIT1

static EventGroupHandle_t s_ev;
static bool               s_started;
static char               s_ip[16] = "0.0.0.0";
static int                s_rssi;
static esp_timer_handle_t s_retry;

/** Static addressing for a bench network. The gateway is taken as .1 of the same
 *  /24, which is what a bench router or a phone hotspot does; anything more
 *  exotic belongs in DHCP. */
static void apply_static_ip(esp_netif_t *netif)
{
    if (g_cfg.static_ip[0] == '\0') {
        return;
    }
    esp_ip4_addr_t ip, gw, mask;
    if (esp_netif_str_to_ip4(g_cfg.static_ip, &ip) != ESP_OK) {
        ESP_LOGW(TAG, "static IP '%s' is not a dotted quad - using DHCP", g_cfg.static_ip);
        return;
    }
    /* Gateway = .1 of the same /24, which is what a bench router or a phone
     * hotspot does; anything more exotic belongs in DHCP. */
    const uint32_t a = ip.addr;
    gw.addr   = ESP_IP4TOADDR(a & 0xFFu, (a >> 8) & 0xFFu, (a >> 16) & 0xFFu, 1);
    mask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    ESP_LOGI(TAG, "static IP %s, gateway " IPSTR " /24", g_cfg.static_ip, IP2STR(&gw));
    esp_netif_dhcpc_stop(netif);
    const esp_netif_ip_info_t info = { .ip = ip, .gw = gw, .netmask = mask };
    esp_netif_set_ip_info(netif, &info);
}

static void on_ip_ready(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    if (id == IP_EVENT_STA_GOT_IP) {
        esp_netif_ip_info_t *ii = &((ip_event_got_ip_t *)data)->ip_info;
        snprintf(s_ip, sizeof s_ip, IPSTR, IP2STR(&ii->ip));
        ESP_LOGI(TAG, "got IP %s (mask " IPSTR ", gw " IPSTR ") - "
                      "the Web UI is on http://%s:%u/", s_ip,
                 IP2STR(&ii->netmask), IP2STR(&ii->gw), s_ip, (unsigned)g_cfg.web_port);
        xEventGroupSetBits(s_ev, BIT_GOT_IP);
    }
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_started) {
        esp_wifi_connect();
    }
}

static void wifi_retry_later(int64_t us)
{
    if (!s_retry) {
        const esp_timer_create_args_t ta = { .callback = retry_cb, .name = "wifi_retry" };
        if (esp_timer_create(&ta, &s_retry) != ESP_OK) {
            s_retry = NULL;
            return;
        }
    }
    esp_timer_stop(s_retry);                 /* NOT_RUNNING is fine */
    esp_timer_start_once(s_retry, (uint64_t)us);
}

static void on_sta(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_CONNECTED) {
        xEventGroupSetBits(s_ev, BIT_CONNECTED);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        xEventGroupClearBits(s_ev, BIT_CONNECTED | BIT_GOT_IP);
        snprintf(s_ip, sizeof s_ip, "0.0.0.0");
        /* An authentication failure or a missing AP does not fix itself by
         * retrying quickly; back off so the radio does not eat the whole power
         * budget while logging at the AP. */
        const bool hopeless = (d->reason == WIFI_REASON_NO_AP_FOUND ||
                               d->reason == WIFI_REASON_AUTH_FAIL ||
                               d->reason == WIFI_REASON_ASSOC_LEAVE);
        const int delay_s = hopeless ? 15 : 3;
        ESP_LOGW(TAG, "disconnected (reason %d) - retrying in %d s", d->reason, delay_s);
        /* Back off with a timer instead of sleeping here: this runs on the system
         * event loop, and blocking it for 15 s would stall every other handler
         * (including the 1PPS/NMEA side of the network stack). */
        if (s_started) {
            wifi_retry_later((int64_t)delay_s * 1000000LL);
        }
    }
}

esp_err_t hc_wifi_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (g_cfg.wifi_ssid[0] == '\0') {
        ESP_LOGW(TAG, "no SSID configured - Wi-Fi stays down "
                      "(CONFIG_HC_WIFI_SSID, or 'WIFI SSID=... PASS=... ON' over the "
                      "command protocol)");
        return ESP_ERR_INVALID_ARG;
    }

    s_ev = xEventGroupCreate();
    if (!s_ev) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    if (!netif) {
        return ESP_ERR_NO_MEM;
    }
    apply_static_ip(netif);

    const wifi_init_config_t wic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wic), TAG, "wifi init");

    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_sta, NULL, NULL), TAG, "sta handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_ready, NULL, NULL), TAG, "ip handler");

    wifi_config_t wc = { 0 };
    hc_copy_str((char *)wc.sta.ssid, sizeof wc.sta.ssid, g_cfg.wifi_ssid);
    hc_copy_str((char *)wc.sta.password, sizeof wc.sta.password, g_cfg.wifi_pass);
    wc.sta.threshold.authmode = (g_cfg.wifi_pass[0] == '\0')
                                ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "set config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");

    /* Modem sleep follows the AP's DTIM, so inbound commands can arrive up to a
     * few hundred ms late - fine for configuration, and it keeps the radio well
     * under the power red line. WIFI_PS_NONE is the option if UDP latency matters. */
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    s_started = true;

    ESP_LOGI(TAG, "joining '%s' (channel scan left to the driver)...", g_cfg.wifi_ssid);
    return ESP_OK;
}

bool hc_wifi_connected(void)
{
    if (!s_ev) {
        return false;
    }
    return (xEventGroupGetBits(s_ev) & (BIT_CONNECTED | BIT_GOT_IP)) ==
           (BIT_CONNECTED | BIT_GOT_IP);
}

const char *hc_wifi_ip(void)
{
    return s_ip[0] ? s_ip : "0.0.0.0";
}

int hc_wifi_rssi(void)
{
    if (!s_started || !hc_wifi_connected()) {
        return 0;
    }
    wifi_ap_record_t r;
    /* This build does not scan, so the driver keeps the record of the AP we are
     * associated with - which is exactly what the UI wants to show. */
    if (esp_wifi_sta_get_ap_info(&r) == ESP_OK) {
        s_rssi = r.rssi;
    }
    return s_rssi;
}

void hc_wifi_set_credentials(const char *ssid, const char *pass)
{
    if (ssid) {
        snprintf(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, "%s", ssid);
    }
    if (pass) {
        snprintf(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, "%s", pass);
    }
    if (!s_started) {
        return;
    }
    /* Re-apply without a reboot: set_config then reconnect. */
    wifi_config_t wc = { 0 };
    hc_copy_str((char *)wc.sta.ssid, sizeof wc.sta.ssid, g_cfg.wifi_ssid);
    hc_copy_str((char *)wc.sta.password, sizeof wc.sta.password, g_cfg.wifi_pass);
    wc.sta.threshold.authmode = (g_cfg.wifi_pass[0] == '\0')
                                ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    hc_wifi_reconnect();
}

void hc_wifi_reconnect(void)
{
    if (!s_started) {
        return;
    }
    ESP_LOGI(TAG, "reconnecting to '%s'", g_cfg.wifi_ssid);
    esp_wifi_disconnect();
}

void hc_wifi_disconnect(void)
{
    if (!s_started) {
        return;
    }
    esp_wifi_disconnect();
    xEventGroupClearBits(s_ev, BIT_CONNECTED | BIT_GOT_IP);
}
#else  /* !CONFIG_HC_ENABLE_WIFI: the radio driver is not in this image */
esp_err_t hc_wifi_start(void) { return ESP_ERR_NOT_SUPPORTED; }
bool hc_wifi_connected(void) { return false; }
const char *hc_wifi_ip(void) { return "(no Wi-Fi build)"; }
int hc_wifi_rssi(void) { return 0; }
void hc_wifi_reconnect(void) { }
void hc_wifi_disconnect(void) { }

void hc_wifi_set_credentials(const char *ssid, const char *pass)
{
    if (ssid != NULL) {
        hc_copy_str(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, ssid);
    }
    if (pass != NULL) {
        hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, pass);
    }
}

#endif
