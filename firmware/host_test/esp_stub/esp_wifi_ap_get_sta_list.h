/* Minimal esp_wifi_ap_get_sta_list.h stand-in for host_test/ only. */
#pragma once
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#ifndef ESP_WIFI_MAX_CONN_NUM
#define ESP_WIFI_MAX_CONN_NUM 15
#endif

typedef struct {
    int num;
    esp_netif_pair_mac_ip_t sta[ESP_WIFI_MAX_CONN_NUM];
} wifi_sta_mac_ip_list_t;

esp_err_t esp_wifi_ap_get_sta_list_with_ip(const wifi_sta_list_t *l,
                                           wifi_sta_mac_ip_list_t *o);
