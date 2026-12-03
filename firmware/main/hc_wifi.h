/**
 * hc_wifi.h — Wi-Fi STA (off by default: SPEC §2.3 power red line).
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

/** Connect using g_cfg.wifi_ssid / wifi_pass / static_ip. Safe to call once. */
esp_err_t hc_wifi_start(void);

bool        hc_wifi_connected(void);
/** Dotted-quad of the STA interface, "0.0.0.0" while down. */
const char *hc_wifi_ip(void);
int         hc_wifi_rssi(void);          /* dBm, 0 = unknown                 */
/** Ask the station to reconnect (after SET SSID/WPASS, or after a long outage). */
void        hc_wifi_reconnect(void);
void        hc_wifi_disconnect(void);
/** Apply new credentials without a reboot (NULL argument = leave unchanged). */
void        hc_wifi_set_credentials(const char *ssid, const char *pass);
