/**
 * hc_wifi.c — Wi-Fi station / soft-AP, one module, role chosen at runtime.
 *
 * Two roles, one interpreter:
 *  - STA  : join the boat's / office's access point.
 *  - soft-AP: the device creates a network. That is what makes a bare bench
 *    reachable at all - no router, no credentials in the image, no reflash: join
 *    the AP, open http://192.168.4.1/, and configure STA from there.
 *
 * The role is runtime state on purpose ('WIFI MODE=...' over PROTOCOL.md), but it
 * is still OFF unless something asks for it: TX bursts reach 480-560 mA against a
 * 500 mA bench budget (SPEC §2.3), and an AP beacon is a 2.4 GHz transmitter
 * 30 cm from the GNSS LNA. The command interface has no authentication, so an AP
 * that appeared by itself would also invite strangers to reconfigure the device.
 */
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#if CONFIG_HC_ENABLE_MDNS
#include "mdns.h"                 /* after sdkconfig.h: the guard needs it */
#endif

#include "hc_cfg.h"
#include "hc_types.h"
#include "hc_wifi.h"

/* With CONFIG_HC_ENABLE_WIFI=n the radio driver is not linked at all; the module
 * then degrades into no-ops that report the real reason instead of pretending to
 * connect, so hc_cmd / hc_udp link and behave the same in every build. */
#if CONFIG_HC_ENABLE_WIFI

static const char *TAG = "wifi";

#define BIT_STA_UP     BIT0        /* associated                                */
#define BIT_GOT_IP     BIT1        /* STA interface has an address              */
#define BIT_AP_UP      BIT2        /* our beacon is running                     */

#define HC_AP_IP       "192.168.4.1"   /* fixed so the Web URL never moves      */
#define HC_AP_MAX_CLI  4u

static EventGroupHandle_t s_ev;
static bool               s_driver_up;      /* esp_wifi_init() done             */
static int                s_mode = HC_WIFI_OFF;
static esp_netif_t       *s_netif_sta;
static esp_netif_t       *s_netif_ap;
static char               s_ip[16] = "0.0.0.0";
static int                s_rssi;
static bool               s_rf_note;
static esp_timer_handle_t s_retry;
static int s_retry_fail_s;          /* consecutive refused attempts, seconds */

/* ---------------------------------------------------------------- IP config */
/** Static addressing for a bench network. The gateway is taken as .1 of the same
 *  /24, which is what a bench router or a phone hotspot does; anything more
 *  exotic belongs in DHCP. Only the STA interface is addressed here - the AP is
 *  always 192.168.4.1 so the documented URL stays true. */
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
    const uint32_t a = ip.addr;
    gw.addr   = ESP_IP4TOADDR(a & 0xFFu, (a >> 8) & 0xFFu, (a >> 16) & 0xFFu, 1);
    mask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    ESP_LOGI(TAG, "static IP %s, gateway " IPSTR " /24", g_cfg.static_ip, IP2STR(&gw));
    esp_netif_dhcpc_stop(netif);
    const esp_netif_ip_info_t info = { .ip = ip, .gw = gw, .netmask = mask };
    esp_netif_set_ip_info(netif, &info);
}

static void remember_ip(const esp_netif_ip_info_t *ii)
{
    snprintf(s_ip, sizeof s_ip, IPSTR, IP2STR(&ii->ip));
}

int hc_wifi_client_list(hc_wifi_client_t *out, int max)
{
    if (out == NULL || max <= 0 || s_mode != HC_WIFI_AP) {
        return 0;
    }
    wifi_sta_list_t l;
    memset(&l, 0, sizeof l);
    if (esp_wifi_ap_get_sta_list(&l) != ESP_OK || l.num == 0) {
        return 0;
    }
    wifi_sta_mac_ip_list_t li;
    memset(&li, 0, sizeof li);
    if (esp_wifi_ap_get_sta_list_with_ip(&l, &li) != ESP_OK) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < li.num && i < l.num && n < max; i++) {
        if (li.sta[i].ip.addr == 0) {
            continue;             /* joined but DHCP has not finished: no address */
        }
        snprintf(out[n].ip, sizeof out[n].ip, IPSTR, IP2STR(&li.sta[i].ip));
        snprintf(out[n].mac, sizeof out[n].mac, "%02X:%02X:%02X:%02X:%02X:%02X",
                 MAC2STR(li.sta[i].mac));
        out[n].rssi = l.sta[i].rssi;
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------ clients */
int hc_wifi_ap_client_count(void)
{
    wifi_sta_list_t l;
    memset(&l, 0, sizeof l);
    if (esp_wifi_ap_get_sta_list(&l) != ESP_OK) {
        return 0;
    }
    return l.num;
}

bool hc_wifi_first_client(char *ip, size_t cap)
{
    if (ip == NULL || cap < 8u) {
        return false;
    }
    ip[0] = '\0';
    if (s_mode != HC_WIFI_AP) {
        return false;
    }
    wifi_sta_list_t l;
    memset(&l, 0, sizeof l);
    if (esp_wifi_ap_get_sta_list(&l) != ESP_OK || l.num == 0) {
        return false;
    }
    wifi_sta_mac_ip_list_t li;
    memset(&li, 0, sizeof li);
    if (esp_wifi_ap_get_sta_list_with_ip(&l, &li) != ESP_OK || li.num == 0) {
        return false;
    }
    /* A station that has not finished DHCP yet reads as 0.0.0.0; sending a
     * datagram there would fail with ENETUNREACH five times a second. */
    for (int i = 0; i < li.num; i++) {
        if (li.sta[i].ip.addr == 0) {
            continue;
        }
        snprintf(ip, cap, IPSTR, IP2STR(&li.sta[i].ip));
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ events  */
static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    if (id == IP_EVENT_STA_GOT_IP) {
        const esp_netif_ip_info_t *ii = &((ip_event_got_ip_t *)data)->ip_info;
        remember_ip(ii);
        xEventGroupSetBits(s_ev, BIT_GOT_IP);
        ESP_LOGI(TAG, "station got IP " IPSTR " (mask " IPSTR ", gw " IPSTR ") - "
                      "Web UI http://%s:%u/, commands to udp/%u",
                 IP2STR(&ii->ip), IP2STR(&ii->netmask), IP2STR(&ii->gw),
                 s_ip, (unsigned)g_cfg.web_port, (unsigned)g_cfg.cmd_port);
    } else if (id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
        const ip_event_assigned_ip_to_client_t *a = data;
        ESP_LOGI(TAG, "gave " IPSTR " to station %02X:%02X:%02X:%02X:%02X:%02X on our AP",
                 IP2STR(&a->ip), a->mac[0], a->mac[1], a->mac[2], a->mac[3], a->mac[4],
                 a->mac[5]);
    }
}

static void wifi_retry_later(int64_t us);   /* defined below; retry_cb re-arms itself */

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_mode != HC_WIFI_STA) {
        return;
    }
    const esp_err_t e = esp_wifi_connect();
    if (e == ESP_OK) {
        s_retry_fail_s = 0;
        return;
    }
    /* A failed esp_wifi_connect() produces NO event, so ignoring the return code
     * stalls the link forever: the device sits at role=STA running=OFF, Web and UDP
     * unreachable, and nothing will ever try again (seen on the bench ~2 min after a
     * drop). Keep trying with a capped backoff and say what the driver answered. */
    s_retry_fail_s = s_retry_fail_s ? s_retry_fail_s * 2 : 5;
    if (s_retry_fail_s > 60) {
        s_retry_fail_s = 60;
    }
    ESP_LOGW(TAG, "reconnect attempt refused: %s - trying again in %d s",
             esp_err_to_name(e), s_retry_fail_s);
    wifi_retry_later((int64_t)s_retry_fail_s * 1000000LL);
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
    esp_timer_stop(s_retry);                 /* ESP_ERR_TIMER_NOT_RUNNING: fine */
    esp_timer_start_once(s_retry, (uint64_t)us);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    switch (id) {
    case WIFI_EVENT_STA_START:
        /* Ignoring this return code used to be the silent failure mode: a
         * refused connect produces NO event, and every retry path here is
         * event-driven - so one early failure (driver busy, SSID not yet
         * set after a corrupt NVS load) meant the station sat at ip=0.0.0.0
         * forever and the bench read it as "Wi-Fi does not auto-connect". */
        if (esp_wifi_connect() != ESP_OK) {
            wifi_retry_later(2000000);
        }
        break;
    case WIFI_EVENT_STA_CONNECTED:
        s_retry_fail_s = 0;
        xEventGroupSetBits(s_ev, BIT_STA_UP);
        break;
    case WIFI_EVENT_STA_DISCONNECTED: {
        wifi_event_sta_disconnected_t *d = data;
        xEventGroupClearBits(s_ev, BIT_STA_UP | BIT_GOT_IP);
        snprintf(s_ip, sizeof s_ip, "0.0.0.0");
        /* An authentication failure or a missing AP does not fix itself by
         * retrying quickly; back off so the radio does not eat the whole power
         * budget while logging at the AP. */
        const bool hopeless = (d->reason == WIFI_REASON_NO_AP_FOUND ||
                               d->reason == WIFI_REASON_AUTH_FAIL ||
                               d->reason == WIFI_REASON_ASSOC_LEAVE);
        const int delay_s = hopeless ? 15 : 3;
        ESP_LOGW(TAG, "station disconnected (reason %d) - retrying in %d s", d->reason, delay_s);
        /* Back off with a timer instead of sleeping here: this runs on the system
         * event loop, and blocking it for 15 s would stall every other handler
         * (including the telemetry task's view of the link). */
        wifi_retry_later((int64_t)delay_s * 1000000LL);
        break;
    }
    case WIFI_EVENT_AP_START: {
        xEventGroupSetBits(s_ev, BIT_AP_UP);
        esp_netif_ip_info_t ii;
        if (s_netif_ap && esp_netif_get_ip_info(s_netif_ap, &ii) == ESP_OK) {
            remember_ip(&ii);
        } else {
            snprintf(s_ip, sizeof s_ip, HC_AP_IP);
        }
        uint8_t ap_pri = 0;
        wifi_second_chan_t ap_sec = WIFI_SECOND_CHAN_NONE;
        if (esp_wifi_get_channel(&ap_pri, &ap_sec) != ESP_OK) {
            ap_pri = g_cfg.ap_channel ? g_cfg.ap_channel : 6u;
        }
        ESP_LOGI(TAG, "soft-AP up: ssid '%s' ch %u, %s - join it, then the Web UI is "
                      "http://%s:%u/ and commands go to udp/%u",
                 g_cfg.ap_ssid[0] ? g_cfg.ap_ssid : CONFIG_HC_AP_SSID,
                 (unsigned)ap_pri,
                 g_cfg.ap_pass[0] ? "WPA2" : "OPEN (bench only)",
                 s_ip, (unsigned)g_cfg.web_port, (unsigned)g_cfg.cmd_port);
        if (g_cfg.ap_pass[0] == '\0') {
            ESP_LOGW(TAG, "the AP has no passphrase: anyone in range can reconfigure "
                          "this device (WIFI APPASS=... with >= 8 characters)");
        }
        if (!s_rf_note) {
            s_rf_note = true;
            ESP_LOGW(TAG, "a soft-AP beacon is a 2.4 GHz transmitter beside the GNSS LNA "
                          "and it beacons continuously; for RF-clean or power-limited runs "
                          "use 'WIFI MODE=OFF' then 'SAVE'");
        }
        break;
    }
    case WIFI_EVENT_AP_STOP:
        xEventGroupClearBits(s_ev, BIT_AP_UP);
        snprintf(s_ip, sizeof s_ip, "0.0.0.0");
        break;
    case WIFI_EVENT_AP_STACONNECTED: {
        const wifi_event_ap_staconnected_t *c = data;
        ESP_LOGI(TAG, "station " MACSTR " joined our AP (%d clients now) - "
                      "http://%s:%u/", MAC2STR(c->mac), hc_wifi_ap_client_count(),
                      s_ip, (unsigned)g_cfg.web_port);
        break;
    }
    case WIFI_EVENT_AP_STADISCONNECTED: {
        const wifi_event_ap_stadisconnected_t *c = data;
        ESP_LOGI(TAG, "station " MACSTR " left our AP (%d clients left)",
                 MAC2STR(c->mac), hc_wifi_ap_client_count());
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------- role plumbing */
static void fill_sta_config(wifi_config_t *wc)
{
    hc_copy_str((char *)wc->sta.ssid, sizeof wc->sta.ssid, g_cfg.wifi_ssid);
    hc_copy_str((char *)wc->sta.password, sizeof wc->sta.password, g_cfg.wifi_pass);
    /* Empty passphrase = open network. Setting the threshold explicitly is what
     * lets the station join an open AP at all (the driver otherwise insists on
     * WPA2 or better). */
    wc->sta.threshold.authmode = (g_cfg.wifi_pass[0] == '\0')
                                 ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
}

static void fill_ap_config(wifi_config_t *wc)
{
    const char *ssid = g_cfg.ap_ssid[0] ? g_cfg.ap_ssid : CONFIG_HC_AP_SSID;
    if (ssid[0] == '\0') {
        ssid = "HybridCompass";
    }
    const size_t l = strnlen(ssid, sizeof wc->ap.ssid);
    memcpy(wc->ap.ssid, ssid, l);
    wc->ap.ssid_len = (uint8_t)l;
    if (g_cfg.ap_pass[0] != '\0') {
        hc_copy_str((char *)wc->ap.password, sizeof wc->ap.password, g_cfg.ap_pass);
        wc->ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc->ap.authmode = WIFI_AUTH_OPEN;
    }
    wc->ap.channel        = g_cfg.ap_channel ? g_cfg.ap_channel : 6u;
    wc->ap.max_connection = HC_AP_MAX_CLI;
    wc->ap.ssid_hidden    = 0;
}

static esp_err_t ensure_driver(void)
{
    if (s_driver_up) {
        return ESP_OK;
    }
    if (!s_ev) {
        /* A previous attempt may have failed after this point; do not leak another
         * group or leave the retry holding a handle nothing registered on. */
        s_ev = xEventGroupCreate();
    }
    if (!s_ev) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    /* esp_event_loop_create_default() is NOT idempotent: hc_udp_start() creates the
     * default loop at boot even when the radio is not armed, and from then on this
     * call answers ESP_ERR_INVALID_STATE. Treating that as fatal made
     * 'WIFI MODE=STA' fail on exactly the device that needs it - one that booted
     * with the role OFF (e.g. after the brown-out guard disabled the radio), where
     * arming the station by command is the documented way back. */
    const esp_err_t loop = esp_event_loop_create_default();
    if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) {
        ESP_RETURN_ON_ERROR(loop, TAG, "event loop");
    }
    /* Both interfaces are created once: switching role then only touches the
     * driver, and the netif handles (and their addresses) stay valid. */
    s_netif_sta = esp_netif_create_default_wifi_sta();
    s_netif_ap  = esp_netif_create_default_wifi_ap();
    if (!s_netif_sta || !s_netif_ap) {
        return ESP_ERR_NO_MEM;
    }
    const wifi_init_config_t wic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wic), TAG, "wifi init");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL), TAG, "wifi handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        IP_EVENT, ESP_EVENT_ANY_ID, on_ip, NULL, NULL), TAG, "ip handler");
    s_driver_up = true;
    return ESP_OK;
}

/** Stop, re-role, start. esp_wifi_set_config() wants the interface stopped, so
 *  a role change is always a full cycle - which is also the honest order for a
 *  radio that is about to change what it transmits. */
static esp_err_t apply_role(int mode)
{
    ESP_RETURN_ON_ERROR(ensure_driver(), TAG, "driver");

#if CONFIG_HC_ENABLE_MDNS
    mdns_free();                           /* not running: fine */
#endif
    esp_wifi_stop();                       /* ESP_ERR_WIFI_NOT_STARTED: fine   */
    xEventGroupClearBits(s_ev, BIT_STA_UP | BIT_GOT_IP | BIT_AP_UP);
    snprintf(s_ip, sizeof s_ip, "0.0.0.0");
    s_rssi = 0;

    if (mode == HC_WIFI_OFF) {
        s_mode = HC_WIFI_OFF;
        ESP_LOGI(TAG, "radio off (WIFI MODE=STA SSID=... PASS=... or WIFI MODE=AP to use it)");
        return ESP_OK;
    }

    const bool sta = (mode == HC_WIFI_STA);
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(sta ? WIFI_MODE_STA : WIFI_MODE_AP),
                        TAG, "set mode");

    wifi_config_t wc;
    memset(&wc, 0, sizeof wc);
    if (sta) {
        if (g_cfg.wifi_ssid[0] == '\0') {
            ESP_LOGW(TAG, "STA mode but no SSID - nothing to join "
                          "(WIFI MODE=STA SSID=name PASS=secret, or CONFIG_HC_WIFI_SSID)");
            return ESP_ERR_INVALID_ARG;
        }
        fill_sta_config(&wc);
        apply_static_ip(s_netif_sta);
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "set sta config");
    } else {
        fill_ap_config(&wc);
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wc), TAG, "set ap config");
    }

    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");

    /* Modem sleep follows the AP's DTIM, so inbound requests can sit at the AP
     * for 100+ ms: measured, every /status.json fetch took ~100-175 ms with
     * MIN_MODEM, and the bench reads that as a laggy web page. Power saving is
     * the right default on USB power, but the debug link is the reason the
     * radio exists at all, so it is off by default (CONFIG_HC_WIFI_NO_POWERSAVE).
     * In AP role the driver ignores this. */
    esp_wifi_set_ps((sta && !CONFIG_HC_WIFI_NO_POWERSAVE) ? WIFI_PS_MIN_MODEM
                                                          : WIFI_PS_NONE);

    /* Measured on the dev board: bringing the radio up from the USB supply trips
     * the brown-out detector. TX current is the part we can trade away, so cap
     * it (0 = leave the driver default). Range is 8..84 in 0.25 dBm steps. */
    if (g_cfg.max_tx_power >= 8u && g_cfg.max_tx_power <= 84u) {
        const esp_err_t t = esp_wifi_set_max_tx_power((int8_t)g_cfg.max_tx_power);
        ESP_LOGI(TAG, "max TX power = %d (0.25 dBm steps, ~%d dBm): %s",
                 (int)g_cfg.max_tx_power, (int)g_cfg.max_tx_power / 4,
                 esp_err_to_name(t));
    }

    s_mode = mode;
    if (sta) {
        ESP_LOGI(TAG, "station starting, joining '%s' (scan left to the driver)...",
                 g_cfg.wifi_ssid);
    }
#if CONFIG_HC_ENABLE_MDNS
    /* The bench stops knowing the IP the moment the hotspot re-dials, and that
     * is how people end up back on the USB cable. <name>.local never changes.
     * _http._tcp so network browsers/discovery tools list it too. */
    if (mdns_init() == ESP_OK) {
        char host[HC_CFG_MDNS_MAX];
        char mac[20];
        char inst[HC_CFG_NAME_MAX + 32];
        hc_cfg_mdns_host(host, sizeof host);
        hc_cfg_mac_str(mac, sizeof mac);
        if (g_cfg.dev_name[0] != '\0') {
            snprintf(inst, sizeof inst, "%s (%s)", g_cfg.dev_name, mac);
        } else {
            snprintf(inst, sizeof inst, "HybridCompass GNSS compass (%s)", mac);
        }
        mdns_hostname_set(host);
        mdns_instance_name_set(inst);
        mdns_service_add(NULL, "_http", "_tcp", (uint16_t)(g_cfg.web_port ? g_cfg.web_port : 80),
                         NULL, 0);
        ESP_LOGI(TAG, "mDNS: http://%s.local/  name='%s' mac=%s (role=%s)",
                 host, g_cfg.dev_name[0] ? g_cfg.dev_name : "HybridCompass",
                 mac, mode == HC_WIFI_AP ? "AP" : "STA");
    }
#endif
    return ESP_OK;
}

esp_err_t hc_wifi_start(void)
{
    return apply_role(hc_cfg_wifi_role());
}

esp_err_t hc_wifi_set_mode(int mode)
{
    /* Arms or silences the driver. It deliberately does NOT touch the stored
     * role: the command layer decides whether a change is persisted, and writing
     * OFF into g_cfg here is what made 'WIFI OFF' survive a reboot. */
    return apply_role(mode);
}

void hc_wifi_apply_config(void)
{
    if (!s_driver_up) {
        return;                       /* nothing running: the next start picks it up */
    }
    if (s_mode == HC_WIFI_STA) {
        wifi_config_t wc;
        memset(&wc, 0, sizeof wc);
        fill_sta_config(&wc);
        const esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "set_config failed (%s)", esp_err_to_name(e));
        }
        hc_wifi_reconnect();
    } else if (s_mode == HC_WIFI_AP) {
        /* SSID / passphrase / channel cannot be changed live: cycle the AP. The
         * joined stations drop and rejoin, which is what they expect anyway. */
        apply_role(HC_WIFI_AP);
    }
}

void hc_wifi_reconnect(void)
{
    if (s_mode != HC_WIFI_STA) {
        return;
    }
    ESP_LOGI(TAG, "reassociating with '%s'", g_cfg.wifi_ssid);
    esp_wifi_disconnect();
    /* A station that never got associated only fires the disconnect event if it
     * had actually connected; arm the retry so a typo fixed over the command
     * interface is picked up even from a cold, never-connected state. */
    wifi_retry_later(500000);
}

void hc_wifi_set_credentials(const char *ssid, const char *pass)
{
    if (ssid != NULL) {
        hc_copy_str(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, ssid);
    }
    if (pass != NULL) {
        hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, pass);
    }
    hc_wifi_apply_config();
}

/* ------------------------------------------------------------------ getters */
int hc_wifi_mode(void)
{
    return s_mode;
}

bool hc_wifi_connected(void)
{
    if (!s_ev) {
        return false;
    }
    return (xEventGroupGetBits(s_ev) & (BIT_STA_UP | BIT_GOT_IP)) ==
           (BIT_STA_UP | BIT_GOT_IP);
}

bool hc_wifi_ready(void)
{
    if (!s_ev) {
        return false;
    }
    const EventBits_t b = xEventGroupGetBits(s_ev);
    if ((b & (BIT_STA_UP | BIT_GOT_IP)) == (BIT_STA_UP | BIT_GOT_IP)) {
        return true;
    }
    /* In AP role there is no route until somebody joins - and pushing into an
     * empty AP only produces log spam. */
    return (b & BIT_AP_UP) && (hc_wifi_ap_client_count() > 0);
}

bool hc_wifi_radio_up(void)
{
    if (!s_ev) {
        return false;
    }
    const EventBits_t b = xEventGroupGetBits(s_ev);
    /* A beacon with nobody joined is still a working radio. app_main's brown-out
     * guard counts good boots; treating an idle hotspot as a failure would turn
     * the radio off on a bench where the PC joins only later. */
    return ((b & (BIT_STA_UP | BIT_GOT_IP)) == (BIT_STA_UP | BIT_GOT_IP)) ||
           ((b & BIT_AP_UP) != 0);
}

const char *hc_wifi_ip(void)
{
    return s_ip[0] ? s_ip : "0.0.0.0";
}

int hc_wifi_rssi(void)
{
    if (s_mode != HC_WIFI_STA || !hc_wifi_connected()) {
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

void hc_wifi_status(hc_wifi_stat_t *s)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof *s);
    s->mode = s_mode;
    s->sta_up = hc_wifi_connected();
    s->ap_up = (s_ev != NULL) && ((xEventGroupGetBits(s_ev) & BIT_AP_UP) != 0);
    s->rssi = hc_wifi_rssi();
    s->ap_clients = (s_mode == HC_WIFI_AP) ? hc_wifi_ap_client_count() : 0;
    /* Read from the driver, not from g_cfg: 'the AP is configured for ch 6' and
     * 'the radio is actually on ch 6' are different claims, and when a laptop
     * cannot see the hotspot that is the first thing worth knowing. */
    uint8_t pri = 0;
    wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
    if (esp_wifi_get_channel(&pri, &sec) == ESP_OK) {
        s->channel = (int)pri;
    }
    snprintf(s->ip, sizeof s->ip, "%s", hc_wifi_ip());
    snprintf(s->mask, sizeof s->mask, "0.0.0.0");
    snprintf(s->gw, sizeof s->gw, "0.0.0.0");
    const esp_netif_t *nif = (s_mode == HC_WIFI_AP) ? s_netif_ap : s_netif_sta;
    if (nif != NULL) {
        esp_netif_ip_info_t ii;
        if (esp_netif_get_ip_info((esp_netif_t *)nif, &ii) == ESP_OK) {
            snprintf(s->mask, sizeof s->mask, IPSTR, IP2STR(&ii.netmask));
            snprintf(s->gw, sizeof s->gw, IPSTR, IP2STR(&ii.gw));
        }
    }
    uint8_t mac[6] = { 0 };
    if (esp_read_mac(mac, (s_mode == HC_WIFI_AP) ? ESP_MAC_WIFI_SOFTAP
                                                 : ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(s->mac, sizeof s->mac, "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

#else  /* !CONFIG_HC_ENABLE_WIFI: the radio driver is not in this image */

static const char *TAG = "wifi";

esp_err_t hc_wifi_start(void)
{
    ESP_LOGW(TAG, "this build has CONFIG_HC_ENABLE_WIFI=n: there is no radio to start");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t hc_wifi_set_mode(int mode)
{
    g_cfg.wifi_mode = (uint8_t)mode;      /* still remembered, so a later build
                                           * with the radio in comes up the same */
    ESP_LOGW(TAG, "CONFIG_HC_ENABLE_WIFI=n - mode recorded but the radio cannot run");
    return ESP_ERR_NOT_SUPPORTED;
}

void hc_wifi_apply_config(void) { }
void hc_wifi_reconnect(void) { }

bool hc_wifi_first_client(char *ip, size_t cap)
{
    if (ip != NULL && cap > 0) {
        ip[0] = '\0';
    }
    return false;
}

int hc_wifi_ap_client_count(void)
{
    return 0;
}

bool hc_wifi_connected(void) { return false; }
bool hc_wifi_ready(void) { return false; }
bool hc_wifi_radio_up(void) { return false; }
int  hc_wifi_mode(void) { return (int)g_cfg.wifi_mode; }
const char *hc_wifi_ip(void) { return "(no Wi-Fi in this build)"; }
int  hc_wifi_rssi(void) { return 0; }

void hc_wifi_status(hc_wifi_stat_t *s)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof *s);
    s->mode = (int)g_cfg.wifi_mode;
    snprintf(s->ip, sizeof s->ip, "-");
    snprintf(s->mask, sizeof s->mask, "-");
    snprintf(s->gw, sizeof s->gw, "-");
    snprintf(s->mac, sizeof s->mac, "-");
}

int hc_wifi_client_list(hc_wifi_client_t *out, int max)
{
    (void)out;
    (void)max;
    return 0;                 /* no radio in this build: nobody can have joined */
}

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
