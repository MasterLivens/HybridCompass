/**
 * hc_wifi.h — Wi-Fi role is a runtime choice: station, soft-AP, or off.
 *
 * Off unless asked (SPEC §2.3 power red line: TX bursts reach 480-560 mA, and a
 * 2.4 GHz beacon next to a GNSS LNA is a variable you do not want during RTK
 * bring-up). Compiling the driver in (CONFIG_HC_ENABLE_WIFI=y) is what makes
 * 'WIFI MODE=STA|AP|OFF' work over PROTOCOL.md without reflashing.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "hc_cfg.h"          /* HC_WIFI_OFF / HC_WIFI_STA / HC_WIFI_AP */

/** What the radio is really doing, as opposed to what g_cfg asked for. */
typedef struct {
    int  mode;               /* HC_WIFI_OFF / HC_WIFI_STA / HC_WIFI_AP  */
    bool sta_up;             /* associated and holding an address       */
    bool ap_up;              /* our own beacon is running               */
    char ip[16];             /* address of the active interface         */
    char mask[16];
    char gw[16];
    char mac[18];            /* our own MAC (STA MAC in STA role)       */
    int  rssi;               /* dBm to the AP we joined; 0 in AP role   */
    int  ap_clients;         /* stations associated with our AP         */
    int  channel;            /* 2.4 GHz channel the radio is on, 0 = off */
} hc_wifi_stat_t;

/** Bring the radio up in the role stored in g_cfg.wifi_mode. Idempotent. */
esp_err_t hc_wifi_start(void);

/** Switch role immediately (STA / AP / OFF). g_cfg.wifi_mode is updated; the
 *  caller decides whether that is worth persisting. */
esp_err_t hc_wifi_set_mode(int mode);

/** Re-push credentials / AP SSID / AP channel into the driver, no reboot. */
void hc_wifi_apply_config(void);

/** Kick a STA re-association (after a wrong passphrase was corrected). */
void hc_wifi_reconnect(void);

/** Legacy shorthand kept for the command layer and the host tests: set the
 *  station credentials (NULL argument = leave unchanged) and re-apply. */
void hc_wifi_set_credentials(const char *ssid, const char *pass);

void hc_wifi_status(hc_wifi_stat_t *s);

/** STA role, associated and addressed: the path to a host outside the LAN. */
bool hc_wifi_connected(void);
/** Something can reach us: a STA address, or an AP with the PC joined. */
bool hc_wifi_ready(void);

/** The radio is up and doing its job, joined or not: a station with an address,
 *  or our own beacon running. This is what the boot-time brown-out guard counts
 *  as a good boot - an idle hotspot is not a failed one. */
bool hc_wifi_radio_up(void);
int  hc_wifi_mode(void);
const char *hc_wifi_ip(void);
int  hc_wifi_rssi(void);

/** First station on our AP, so an unconfigured telemetry push can find the one
 *  laptop that joined. false = nobody there (or the radio is not in AP role). */
bool hc_wifi_first_client(char *ip, size_t cap);

/** One station associated with our soft-AP. */
typedef struct {
    char ip[16];
    char mac[18];
    int  rssi;              /* dBm, 0 = not reported */
} hc_wifi_client_t;

/** Who has joined our AP (AP role only). Returns the number filled in, 0..max. */
int hc_wifi_client_list(hc_wifi_client_t *out, int max);

/** Stations currently associated with our soft-AP (0 in other roles). */
int hc_wifi_ap_client_count(void);
