/**
 * hc_pps.h — dual 1PPS capture (GPIO11 = GNSS1, GPIO14 = GNSS2).
 *
 * Primary path (CONFIG_HC_USE_MCPWM_CAPTURE=y, SPEC §5.1): one MCPWM capture
 * timer (APB = 80 MHz => 12.5 ns) with two capture channels, both timestamps
 * taken in hardware, so the cable/skew measurement is free of FreeRTOS and
 * Wi-Fi jitter.  Fallback: GPIO ISR + esp_timer_get_time() (~1-3 us).
 *
 * The two PPS edges of the same second give the inter-receiver skew directly;
 * the epoch pairing in gnss_rx.c must agree with it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t n_edges;
    int64_t  last_edge_us;      /* esp_timer time of the last rising edge   */
    uint64_t last_cap_raw;      /* raw capture-timer count                  */
    int64_t  period_ns;         /* measured 1PPS period                     */
    int64_t  skew_ns;           /* this antenna's edge minus the other one  */
    int32_t  jitter_ns;         /* 1-sigma jitter estimate                  */
    bool     locked;            /* >= 8 consecutive periods within 2 ms     */
} hc_pps_stat_t;

esp_err_t hc_pps_init(void);
const hc_pps_stat_t *hc_pps_status(int ant);
bool hc_pps_both_locked(void);

#ifdef __cplusplus
}
#endif
