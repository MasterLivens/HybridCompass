/**
 * jig_test.h — automatic turntable test runner for compass heading accuracy.
 *
 * First test (indoor): MAG — rotate the turntable in steps and compare the
 * compass's published magnetic heading (hdg_mag) change against the motor
 * angle change.  The same runner accepts GNSS (hdg_true) and later INTEG
 * profiles, keeping the two outputs tested separately before integration.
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
    float step_deg, dwell_s, rpm, settle_s;
    char  msg[160];
    float rms_mag, max_mag;
    float rms_true, max_true;
    bool  have_mag_stats, have_true_stats;
} jig_test_status_t;

void jig_test_init_lock(void);
esp_err_t jig_test_start(const char *kind, float step_deg, float dwell_s,
                         float rpm, float settle_s, char *msg, size_t cap);
void jig_test_stop(void);
void jig_test_status_get(jig_test_status_t *out);
/** Build CSV of collected rows; returns bytes written. */
size_t jig_test_csv(char *buf, size_t cap);
