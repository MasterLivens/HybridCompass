/* Minimal esp_netif.h stand-in for host_test/ only (declarations, not behaviour). */
#pragma once
#include "esp_err.h"
#include "esp_event.h"
#include <stdint.h>

typedef void esp_netif_t;

typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { uint8_t mac[6]; esp_ip4_addr_t ip; } esp_netif_pair_mac_ip_t;
typedef struct {
    esp_ip4_addr_t ip, gw, netmask;
} esp_netif_ip_info_t;

#define ESP_IP4TOADDR(a, b, c, d) \
    (((uint32_t)(a) & 0xFFu) | (((uint32_t)(b) & 0xFFu) << 8) | \
     (((uint32_t)(c) & 0xFFu) << 16) | (((uint32_t)(d) & 0xFFu) << 24))
#define IPSTR "%d.%d.%d.%d"
#define IP2STR(ip) (ip)->addr & 0xFF, ((ip)->addr >> 8) & 0xFF, \
                   ((ip)->addr >> 16) & 0xFF, ((ip)->addr >> 24) & 0xFF

esp_err_t esp_netif_init(void);
esp_netif_t *esp_netif_create_default_wifi_sta(void);
esp_netif_t *esp_netif_create_default_wifi_ap(void);
esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *i);
esp_err_t esp_netif_dhcpc_stop(esp_netif_t *n);
esp_err_t esp_netif_set_ip_info(esp_netif_t *n, const esp_netif_ip_info_t *i);
esp_err_t esp_netif_str_to_ip4(const char *src, esp_ip4_addr_t *dst);
char *esp_ip4addr_ntoa(const esp_ip4_addr_t *addr, char *buf, int buflen);

/* IP events */
ESP_EVENT_DECLARE_BASE(IP_EVENT);
#define IP_EVENT_STA_GOT_IP 0
#define IP_EVENT_ASSIGNED_IP_TO_CLIENT 3
typedef struct { esp_netif_ip_info_t ip_info; } ip_event_got_ip_t;
typedef struct {
    esp_netif_t *esp_netif;
    esp_ip4_addr_t ip;
    uint8_t mac[6];
    char hostname[1];
} ip_event_assigned_ip_to_client_t;
