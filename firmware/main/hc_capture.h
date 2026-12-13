/* Codex 2026-12-05: optional, loss-accounted UART capture, before parsing. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "hc_pps.h"

esp_err_t hc_capture_init(void);
void hc_capture_push(int ant, const uint8_t *data, size_t n, int64_t rx_us,
                     const hc_pps_stat_t *pps);
int hc_capture_command(const char *arg, char *out, size_t cap);
