/**
 * hc_web.h — tiny HTTP UI over esp_http_server (behind CONFIG_HC_ENABLE_WIFI).
 *
 *   GET /              status page (attitude, solution quality, satellite table)
 *   GET /status.json   the same data as JSON, polled by the page
 *   GET /cmd?c=<line>  run one hc_cmd command, reply text/plain
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t hc_web_start(void);
void      hc_web_stop(void);
bool      hc_web_running(void);
int       hc_web_client_count(void);   /* rough liveness indicator for the UI */
/** Let the Web UI show the UDP push state (called by hc_udp_start). */
void      hc_web_report_udp(bool running, int port);
/** WebSocket status-push rate: 0 = push off, else 1..50 Hz (default 20).
 *  Runtime only, not NVS: a bench viewing preference, not a navigation
 *  setting. 'WS HZ=n' on any transport changes it. */
void      hc_web_set_push_hz(int hz);
int       hc_web_push_hz(void);
