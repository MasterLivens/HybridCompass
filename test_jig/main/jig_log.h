/**
 * jig_log.h — in-RAM copy of the esp_log stream, readable over the network.
 *
 * The USB serial port is the only way to see ESP_LOG output, and the cable is
 * exactly what the bench wants to stop using. Install jig_log_capture_init()
 * once at boot: every vprintf'd log line is mirrored into a small ring that
 * /log (Web) and 'LOG' (any command transport) can read. Nothing here is
 * published to navigation consumers; it is debug plumbing, and it fails
 * silently (dropped lines counted) if the ring is too small - never blocks.
 */
#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

/** Hook esp_log_set_vprintf. Call once, early. ring_kb clamps to 2..64. */
esp_err_t jig_log_capture_init(int ring_kb);

/** Seq number the NEXT captured line will carry (0 = capture off). */
uint32_t jig_log_seq(void);

/** Number of lines dropped so far (ring overflow, or never captured). */
uint32_t jig_log_dropped(void);

/**
 * Copy captured lines with seq > since into out (NUL-terminated).
 * Older lines may already be gone (see jig_log_dropped). Returns bytes used
 * and stores the newest 'since' value for the next call in *next.
 */
size_t jig_log_tail(uint32_t since, char *out, size_t cap, uint32_t *next);

/** Forget everything (lines stay gone; seq never rewinds). */
void jig_log_capture_clear(void);

/** Feed one line (used by the vprintf hook; also the host-test entry). */
void jig_log_capture_write(const char *line, size_t len);
