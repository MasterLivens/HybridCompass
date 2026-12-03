/**
 * hc_cfg.h — NVS-backed user parameters (baseline, mounting offset, magnetic
 * variation, hard/soft-iron calibration, bus addresses).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define HC_CFG_HOST_MAX 40      /* IPv4 dotted quad or hostname            */
#define HC_CFG_SSID_MAX  33
#define HC_CFG_PASS_MAX  64

typedef struct {
    /* ---- network (M5): UDP telemetry push, command server, Web UI ----
     * The fields always exist (so the command interpreter behaves identically in
     * every build), but the radio itself is behind CONFIG_HC_ENABLE_WIFI: TX
     * bursts reach 480-560 mA and the bench supply has a 500 mA red line
     * (SPEC §2.3). Everything here is runtime-settable over PROTOCOL.md. */
    bool     wifi_enable;           /* WIFI ON/OFF; join at boot if SSID set */
    char     wifi_ssid[HC_CFG_SSID_MAX];
    char     wifi_pass[HC_CFG_PASS_MAX];
    char     static_ip[16];         /* empty = DHCP                          */
    char     tlm_host[HC_CFG_HOST_MAX];
    uint16_t tlm_port;
    uint16_t cmd_port;
    uint16_t web_port;
    uint8_t  tlm_rate_hz;           /* 0 = paused (destination kept)         */
    bool     tlm_enabled;
    bool     web_enabled;

    /* geometry / installation */
    float baseline_m;         /* rigid antenna baseline, metres          */
    float heading_offset_deg; /* bow arrow offset of the baseline (deg)  */
    /* Installation rotation of the IMU/magnetometer board relative to the
     * antenna baseline plane. On the bench the module is only "roughly level";
     * on the product the PCBA is glued between the antennas at some angle.
     * Small-angle correction: vehicle attitude = board attitude + these two
     * offsets, applied before magnetic tilt compensation and before the
     * carrier-phase pitch window. Yaw misalignment is heading_offset_deg. */
    float mount_roll_deg;
    float mount_pitch_deg;
    float mag_yaw_deg;        /* compass X axis vs reference direction, deg */
    float declination_deg;    /* magnetic variation, E positive          */
    bool  declination_set;    /* user entered a legal value -> HDT ok    */

    /* magnetometer calibration (offset + per-axis scale) */
    float mag_offset[3];
    float mag_scale[3];
    bool  mag_calibrated;
    float mag_field_nominal_uT;

    /* bus */
    uint8_t  n2k_src_addr;
    uint16_t nmea0183_baud;

    /* live calibration session (not persisted) */
    bool  cal_running;
    float cal_min[3];
    float cal_max[3];
    uint32_t cal_n;
} hc_cfg_t;

extern hc_cfg_t g_cfg;

#ifdef __cplusplus
extern "C" {
#endif

void hc_cfg_set_defaults(void);
esp_err_t hc_cfg_load(void);     /* NVS init + load, defaults on first run */
/** Clamp/validate every value after an external (socket-driven) change. */
void hc_cfg_sanitize(void);

esp_err_t hc_cfg_save(void);

/** Toggle/advance the min/max magnetometer calibration capture. */
void hc_magcal_begin(void);
void hc_magcal_extend(const float mag[3]);
bool hc_magcal_finish(void);     /* computes offsets/scales, returns success */

#ifdef __cplusplus
}
#endif
