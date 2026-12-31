/**
 * jig_compass.h — poll the compass device's /status.json over Wi-Fi.
 *
 * The jig controller is an independent ESP32-S3; it reads the compass's already
 * published outputs (hdg_true / hdg_mag) instead of touching the compass
 * firmware. Polling at 5 Hz is enough for the static sweep tests; later dynamic
 * tests can switch to UDP telemetry without changing the test runner (the
 * state struct just carries both headings).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool    online;
    char    host[40];
    bool    valid;
    bool    fix;                /* LC29H fixed heading (TAR quality == 4) */
    bool    has_fix;
    int     qual;               /* LC29H TAR quality (4 = Fixed, 5 = Float) */
    bool    has_qual;
    float   bl_m;               /* measured baseline length from TAR */
    float   acc_deg;            /* heading accuracy estimate from TAR */
    bool    has_bl, has_acc;
    bool    has_mag, has_true, has_cal, has_raw;
    float   hdg_mag, hdg_true, magcalhd, maghdg;
    char    src[16];
    char    magcal[16];
    float   roll_deg, pitch_deg, rot_dps, b_uT;
    float   magx_uT, magy_uT, magz_uT;
    bool    has_roll, has_pitch, has_rot, has_b;
    bool    has_magvec;
    int64_t ts_us;              /* local time of the last successful poll     */
    uint32_t polls_ok, polls_err;
    char    last_err[64];
} jig_compass_state_t;

void jig_compass_start(void);
void jig_compass_set_host(const char *host);
void jig_compass_status(jig_compass_state_t *out);
