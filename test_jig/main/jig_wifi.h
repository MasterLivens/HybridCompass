/**
 * jig_wifi.h — Wi-Fi for the test-jig controller: station link to the bench AP
 * (LivensOffice2 by default via Kconfig overlay) + always-on fallback soft-AP
 * so the Web UI is reachable at 192.168.4.1 even when the configured AP is down.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

typedef struct {
    bool sta_connected;
    char sta_ip[16];
    char ssid[33];
    int  rssi;
    char ap_ssid[33];
    char ap_ip[16];
} jig_wifi_status_t;

esp_err_t jig_wifi_init(void);
void      jig_wifi_apply_config(void);
void      jig_wifi_status(jig_wifi_status_t *out);
