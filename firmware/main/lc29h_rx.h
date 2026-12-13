/**
 * lc29h_rx.h — Quectel LC29H(EA) UART receiver backend.
 *
 * Compiled when CONFIG_HC_GNSS_BACKEND_LC29HEA=y (isolated from the TAU1201
 * raw carrier-phase collector gnss_rx.c + hc_timebase.c).
 *
 * Implements the standard hc_gnss_* interface from gnss_rx.h so app_main,
 * nav_out, hc_web, hc_cmd and hc_tlm work unchanged, plus hc_lc29h_heading()
 * to deliver $PQTMTAR / $xxHDT attitude measurements to the EKF solver.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "hc_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Fetch the freshest external heading ($PQTMTAR preferred over $xxHDT) from
 * either GNSS1 or GNSS2. Returns true if a measurement younger than max_age_ms
 * (0 = any age) is available.
 */
bool hc_lc29h_heading(hc_ext_heading_t *out, int *out_ant, int max_age_ms);

/** Send a framed NMEA/PQTM/PAIR command ("$<body>*XX\r\n") to ant (0 or 1). */
esp_err_t hc_lc29h_send_nmea(int ant, const char *body);

/** Copy the last received $PQTMVERNO version string for ant (0 or 1). */
bool hc_lc29h_version(int ant, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
