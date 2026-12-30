/**
 * jig_cfg.h — NVS-backed runtime configuration for the test-jig controller.
 * Compile-time defaults (Wi-Fi SSID/password, pins) come from Kconfig; the
 * values can later be changed from the Web UI and survive a reboot.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define JIG_SSID_MAX 33
#define JIG_PASS_MAX 65

typedef struct {
    char     wifi_ssid[JIG_SSID_MAX];
    char     wifi_pass[JIG_PASS_MAX];
    char     compass_host[40];   /* compass device IP/URL for status.json polling */

    /* ZDT X42S Emm firmware geometry / motion defaults. */
    uint32_t steps_per_rev;   /* microstep * motor full steps; default 16*200 = 3200 */
    float    gear_ratio;      /* motor revolutions per output-revolution (1 = direct) */
    bool     dir_invert;      /* flip 00-CW / 01-CCW mapping if mechanism is reversed */
    uint16_t move_rpm;        /* default position-mode speed, RPM */
    uint8_t  move_acc;        /* Emm acceleration profile 0..255 */
} jig_cfg_t;

extern jig_cfg_t g_jcfg;

void jig_cfg_set_defaults(void);
esp_err_t jig_cfg_load(void);
esp_err_t jig_cfg_save(void);
void jig_cfg_sanitize(void);
