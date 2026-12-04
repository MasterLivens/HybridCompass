/**
 * nav_out.h — marine bus output (SPEC §5.1 Core 0 tasks).
 *
 * NMEA2000 (TWAI @250 kbit/s, isolated TJA1051):
 *   PGN 127250 Vessel Heading, PGN 127257 Attitude, PGN 127251 Rate of Turn,
 *   plus a basic ISO 11783 address claim (PGN 60928).
 * NMEA0183 (isolated RS-422, 4800/38400):
 *   $HEHDT / $HEHDM / $HEROT (+ optional GGA pass-through).
 *
 * Field encodings verified against the canboat PGN database:
 *   ANGLE_UFIX16 / ANGLE_FIX16 = 1e-4 rad, ROTATION_FIX32 = 3.125e-8 rad/s,
 *   null = all bits 1.
 * The hard rule of SPEC §5.2 #1 is enforced here: HDT / PGN127250 with
 * Reference=true are only emitted when nav.valid is true and the source is
 * legal; a bare magnetometer value is exported as HDM / Reference=magnetic.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "hc_types.h"

#define HC_N2K_PGN_HEADING   127250u
#define HC_N2K_PGN_ROT       127251u
#define HC_N2K_PGN_ATTITUDE  127257u
#define HC_N2K_PGN_ADDR_CLM  60928u

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t hc_n2k_init(void);
bool      hc_n2k_enabled(void);
uint32_t  hc_n2k_tx_frames(void);
uint32_t  hc_n2k_tx_errors(void);

/** One NMEA2000 heading/attitude/ROT burst; SID increments internally. */
void hc_n2k_tick(const hc_nav_t *nav, bool send_attitude);

esp_err_t hc_nmea0183_init(uint32_t baud);
bool      hc_nmea0183_enabled(void);

/** Change the 0183 line rate while running (uart_setattr on the installed
 *  driver): 'SET BAUD0183=' should not need a reboot. Returns ESP_ERR_NOT_FOUND
 *  when there is no driver to re-time (0183 output disabled in this build). */
esp_err_t hc_nmea0183_set_baud(uint32_t baud);

/** The rate the driver is actually running at (not merely what NVS holds). */
uint32_t  hc_nmea0183_baud(void);
uint32_t  hc_nmea0183_tx_lines(void);
uint32_t  hc_nmea0183_rx_bytes(void);

/** Command lines answered on this port (same grammar as UDP/Web/USB). */
uint32_t  hc_nmea0183_cmd_count(void);

/** Emit the legal subset of sentences for the current solution. */
void hc_nmea0183_tick(const hc_nav_t *nav);

/** Echo the GNSS1 GGA sentence (pass-through) — pass NULL to skip. */
void hc_nmea0183_set_gga(const char *gga_line_or_null);

/** Drain (and optionally interpret) the 0183 UART's RX ring. Call periodically. */
void hc_nmea0183_poll(void);

#ifdef __cplusplus
}
#endif
