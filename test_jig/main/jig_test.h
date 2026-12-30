/**
 * jig_test.h — automatic turntable test runner for compass heading accuracy.
 *
 * MAG test compares compass outputs against motor angle changes:
 *   - published hdg_mag (EKF/fused) and hdg_true
 *   - direct calibrated magnetometer heading magcalhd (and raw maghdg)
 *   - IMU stability fields (roll/pitch/rot/B) for fixture-vibration diagnosis
 * Supports SETTLE + optional QUIET wait (IMU quiet time) before each sample.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "esp_err.h"

#define JIG_TEST_MAX_ROWS 128

typedef struct {
    bool  running, done, aborted;
    char  kind[8];              /* MAG | GNSS | INTEG                         */
    int   total, idx, rows;
    float step_deg, dwell_s, rpm, settle_s, quiet_s;
    char  msg[160];
    float rms_mag, max_mag;
    float rms_true, max_true;
    float rms_magcal, max_magcal;
    bool  have_mag_stats, have_true_stats, have_magcal_stats;
} jig_test_status_t;

void jig_test_init_lock(void);
esp_err_t jig_test_start(const char *kind, float step_deg, float dwell_s,
                         float rpm, float settle_s, float quiet_s,
                         char *msg, size_t cap);
void jig_test_stop(void);
void jig_test_status_get(jig_test_status_t *out);
/** Build CSV of collected rows; returns bytes written. */
size_t jig_test_csv(char *buf, size_t cap);
