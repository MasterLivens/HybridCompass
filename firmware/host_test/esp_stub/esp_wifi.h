/* Minimal esp_wifi.h stand-in for host_test/ only (declarations, not behaviour). */
#pragma once
#include "esp_err.h"
#include "esp_event.h"
#include <stdint.h>

typedef enum { WIFI_MODE_NULL = 0, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA } wifi_mode_t;
typedef enum { WIFI_IF_STA = 0, WIFI_IF_AP = 1 } wifi_interface_t;
typedef enum { WIFI_AUTH_OPEN = 0, WIFI_AUTH_WPA2_PSK = 3 } wifi_auth_mode_t;
typedef enum { WIFI_PS_NONE = 0, WIFI_PS_MIN_MODEM = 1 } wifi_ps_type_t;

#define WIFI_REASON_NO_AP_FOUND   201
#define WIFI_REASON_AUTH_FAIL     202
#define WIFI_REASON_ASSOC_LEAVE   8

ESP_EVENT_DECLARE_BASE(WIFI_EVENT);
#define WIFI_EVENT_STA_START      0
#define WIFI_EVENT_STA_STOP       1
#define WIFI_EVENT_STA_CONNECTED  4
#define WIFI_EVENT_STA_DISCONNECTED 5
#define WIFI_EVENT_AP_START         12
#define WIFI_EVENT_AP_STOP          13
#define WIFI_EVENT_AP_STACONNECTED  14
#define WIFI_EVENT_AP_STADISCONNECTED 15

typedef struct { wifi_auth_mode_t authmode; uint8_t reserved[3]; } wifi_threshold_auth_t;
typedef struct {
    uint8_t ssid[33];
    uint8_t password[64];
    uint8_t bssid_set;
    uint8_t bssid[6];
    wifi_threshold_auth_t threshold;
} wifi_sta_config_t;
typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
    uint8_t ssid_len;
    uint8_t channel;
    wifi_auth_mode_t authmode;
    uint8_t ssid_hidden;
    uint8_t max_connection;
    uint16_t beacon_interval;
} wifi_ap_config_t;
typedef struct { wifi_sta_config_t sta; wifi_ap_config_t ap; } wifi_config_t;
typedef struct { int dummy; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() { 0 }

typedef struct { int8_t rssi; uint8_t channel; uint8_t ssid[33]; } wifi_ap_record_t;
typedef struct { uint8_t ssid[33]; uint8_t bssid[6]; uint16_t reason; } wifi_event_sta_connected_t;
typedef struct { uint8_t ssid[33]; uint8_t bssid[6]; uint16_t reason; } wifi_event_sta_disconnected_t;
typedef struct { uint8_t mac[6]; uint16_t aid; } wifi_event_ap_staconnected_t;
typedef struct { uint8_t mac[6]; uint16_t aid; } wifi_event_ap_stadisconnected_t;

/* Station list of our own soft-AP (values are stubs, shapes are IDF v6). */
typedef struct {
    uint8_t mac[6];
    int8_t  rssi;
    uint32_t phy_11b: 1, phy_11g: 1, phy_11n: 1, phy_lr: 1, phy_11a: 1,
             phy_11ac: 1, phy_11ax: 1, is_mesh_child: 1, reserved: 24;
} wifi_sta_info_t;
typedef struct { int num; int max; wifi_sta_info_t sta[10]; } wifi_sta_list_t;

esp_err_t esp_wifi_init(const wifi_init_config_t *c);
esp_err_t esp_wifi_set_mode(wifi_mode_t m);
esp_err_t esp_wifi_set_config(wifi_interface_t i, wifi_config_t *c);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_ap_get_sta_list(wifi_sta_list_t *l);
typedef enum { WIFI_SECOND_CHAN_NONE = 1, WIFI_SECOND_CHAN_ABOVE = 2,
                  WIFI_SECOND_CHAN_BELOW = 3 } wifi_second_chan_t;
esp_err_t esp_wifi_get_channel(uint8_t *primary, wifi_second_chan_t *second);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_wifi_set_ps(wifi_ps_type_t t);
esp_err_t esp_wifi_set_max_tx_power(int8_t p);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *r);
