/**
 * hc_cfg.h — NVS-backed user parameters (baseline, mounting offset, magnetic
 * variation, hard/soft-iron calibration, bus addresses).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define HC_CFG_HOST_MAX 40      /* IPv4 dotted quad or hostname            */
#define HC_CFG_NAME_MAX  24     /* human label shown in mDNS/Web/ID        */
#define HC_CFG_MDNS_MAX  32     /* mDNS label: <= 63 total, keep room       */
#define HC_CFG_SSID_MAX  33
#define HC_CFG_PASS_MAX  64

/* Runtime Wi-Fi role. Deliberately not compile-time: esp_wifi is in the image
 * whenever CONFIG_HC_ENABLE_WIFI=y, and 'WIFI MODE=STA|AP|OFF' switches role
 * without a reflash. The radio stays down unless something asks for it. */
#define HC_WIFI_OFF 0u
#define HC_WIFI_STA 1u
#define HC_WIFI_AP  2u

typedef struct {
    /* ---- network (M5): UDP telemetry push, command server, Web UI ----
     * The fields always exist (so the command interpreter behaves identically in
     * every build), but a 2.4 GHz transmitter 30 cm from a GNSS LNA, and TX
     * bursts of 480-560 mA against a 500 mA bench red line (SPEC §2.3), mean the
     * role is a runtime choice that has to be visible in the logs. */
    uint8_t  wifi_mode;             /* HC_WIFI_OFF / _STA / _AP              */
    char     wifi_ssid[HC_CFG_SSID_MAX];
    char     wifi_pass[HC_CFG_PASS_MAX];
    char     static_ip[16];         /* empty = DHCP (STA interface)          */
    /* Soft-AP role: no router and no reflash needed to reach the Web UI, which is
     * how a bare bench brings the network layer up. Address is fixed at
     * 192.168.4.1 so the URL never moves. */
    char     ap_ssid[HC_CFG_SSID_MAX];
    char     ap_pass[HC_CFG_PASS_MAX];   /* empty = open AP (bench only)     */
    uint8_t  ap_channel;            /* 1..13                                 */
    uint8_t  max_tx_power;        /* 0.25 dBm steps, 8..84; 0 = driver max.  
                                  * Lower it on a weak USB supply: this board
                                  * brown-outs when the radio starts.        */
    /* Boot counter, not a user parameter: how many boots in a row armed the radio
     * without it ever reporting a link. The dev board brown-outs during RF
     * bring-up on a USB supply, and a board that brown-out-loops can corrupt the
     * very NVS it is writing, so the firmware stops trying (see app_main). */
    uint8_t  radio_boot_tries;
    /* Device identity. Two devices on one LAN used to be indistinguishable:
     * both shouted the same compiled mDNS name (collision), and a UDP host
     * listening on 18101 could not tell whose HDT it was logging. The mDNS
     * hostname always carries the last two MAC octets unless the user pins a
     * HOST= explicitly; NAME is the human label in the browser/ID. */
    char     dev_name[HC_CFG_NAME_MAX];
    char     mdns_host[HC_CFG_MDNS_MAX];
    char     tlm_host[HC_CFG_HOST_MAX];
    uint16_t tlm_port;
    uint16_t cmd_port;
    uint16_t web_port;
    uint8_t  tlm_rate_hz;           /* 0 = paused (destination kept)         */
    uint8_t  ws_push_hz;            /* WebSocket status push, Hz (0 = page polls; 20 default) */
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

    /* magnetometer calibration: c = M * (mag - offset).
     * Legacy diagonal calibration keeps using magic_scale; the 3x3 matrix adds
     * cross-axis soft-iron / sensor-axis-misalignment correction (the 1st/2nd
     * harmonic residual seen on the turntable cannot be represented by per-axis
     * scale alone). mag_mat_set distinguishes a loaded matrix from a memset
     * config in host tests that only sets mag_scale. */
    float mag_offset[3];
    float mag_scale[3];
    float mag_mat[3][3];
    bool  mag_mat_set;
    bool  mag_calibrated;
    float mag_field_nominal_uT;

    /* bus */
    uint8_t  n2k_src_addr;
    /* 32-bit on purpose. 'SET BAUD0183=115200' stored as uint16_t came back as
     * 49664 (115200 - 65536): the port worked for the session and then booted out
     * of step with everything on the other end of the RS-422 line. */
    uint32_t nmea0183_baud;

    /* Live only, never written to NVS.  'WIFI OFF' silences the radio for THIS
     * boot without forgetting the configured role: a device that has credentials
     * must come back up by itself after a reboot, otherwise every power cycle
     * leaves it unreachable over IP until someone types WIFI ON.  Use
     * 'WIFI OFF SAVE' when silence should actually stick. */
    bool  wifi_silenced;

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
/* Identity strings shared by mDNS / Web / command layer. hc_cfg_mdns_host()
 * returns the mDNS label: the user's HOST= if set, else the compiled default
 * with the MAC suffix appended so two units can never collide. */
void hc_cfg_mdns_host(char *out, size_t cap);
void hc_cfg_mac_str(char *out, size_t cap);

esp_err_t hc_cfg_load(void);     /* NVS init + load, defaults on first run */
/** Clamp/validate every value after an external (socket-driven) change. */
void hc_cfg_sanitize(void);

/** The role the radio should actually run in right now: the stored role, or OFF
 *  while 'WIFI OFF' is in force this boot.  Read this, not g_cfg.wifi_mode. */
int hc_cfg_wifi_role(void);

esp_err_t hc_cfg_save(void);

/** Toggle/advance the min/max magnetometer calibration capture. */
void hc_magcal_begin(void);
void hc_magcal_extend(const float mag[3]);
bool hc_magcal_finish(void);     /* computes offsets/scales, returns success */

#ifdef __cplusplus
}
#endif
