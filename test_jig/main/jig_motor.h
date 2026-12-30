/**
 * jig_motor.h — ZDT X42S second-gen closed-loop stepper over TTL UART.
 *
 * Assumptions (matches the factory default Emm firmware):
 *   - 115200 8N1, motor address 1, fixed checksum byte 0x6B
 *   - position mode FD: speed in RPM, accel 0..255, pulses BE32, mode 00/01/02
 *   - read realtime position 36: [addr][36][sign][pos_be32][6B]
 *     Emm angle = pos * 360 / 65536
 *   - status 3A: bit0 enabled, bit1 reached, bit2/3 stall flags
 *
 * All protocol knowledge lives here so it can be replaced after the bring-up
 * probe (units, direction, checksum) without touching Web/CLI code.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "esp_err.h"

typedef struct {
    bool     online;
    int64_t  last_ok_us;
    uint32_t rx_ok, rx_err, timeouts;

    /* Latest 0x36 reply */
    bool     pos_valid;
    bool     pos_neg;
    uint32_t pos_raw;            /* raw 16-bit/32-bit counter as returned         */
    float    pos_motor_deg;      /* signed angle in motor shaft frame, Emm units   */
    float    pos_deg;            /* output/table angle = motor angle / gear_ratio  */

    /* Latest 0x3A status flags */
    bool     stat_valid;
    uint8_t  flags;
    bool     enabled;            /* bit0 Ens_TF                                    */
    bool     reached;            /* bit1 Prf_TF                                    */
    bool     stall;              /* bit2 Cgi_TF or bit3 Cgp_TF                    */

    /* 0x1F version */
    bool     ver_known;
    uint16_t fw_ver;
    uint8_t  hw_series, hw_type, hw_ver;
    char     ver_text[48];

    char     last_err[96];
    char     last_rx_hex[96];    /* last raw reply bytes for debug                 */
} jig_motor_status_t;

esp_err_t jig_motor_init(void);
void      jig_motor_status_get(jig_motor_status_t *out);

esp_err_t jig_motor_enable(bool en, char *msg, size_t cap);
esp_err_t jig_motor_stop(char *msg, size_t cap);
esp_err_t jig_motor_zero(char *msg, size_t cap);
esp_err_t jig_motor_read_pos(char *msg, size_t cap);
esp_err_t jig_motor_read_status(char *msg, size_t cap);
esp_err_t jig_motor_read_version(char *msg, size_t cap);

/** Absolute position move (0..360 deg table frame, Emm mode 01). */
esp_err_t jig_motor_move_abs(float deg, float rpm, int acc, char *msg, size_t cap);
/** Relative move (signed degrees, Emm mode 02 relative to current position). */
esp_err_t jig_motor_move_rel(float deg, float rpm, int acc, char *msg, size_t cap);

/** Send arbitrary bytes (for protocol probing); returns response bytes hex. */
esp_err_t jig_motor_raw(const uint8_t *tx, size_t n,
                        char *rx_hex, size_t cap, uint32_t wait_ms);
