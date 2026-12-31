/**
 * imu_mag.h — I2C 9-axis front end (SPEC §4).
 *
 * Auto-probes the bus at boot:
 *   0x6A  LSM6DS3TR-C   (production U4)      -> native driver
 *   0x6B  ISM330DHCX    (SEN-19895, alt)     -> native driver
 *   0x30  MMC5983MA     (production U5)      -> native driver, SET/RESET degauss
 *   0x4A/0x4B BNO085    (J9 add-on)          -> detected; SHTP driver = M4+
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HC_IMU_NONE = 0,
    HC_IMU_LSM6DS3,
    HC_IMU_ISM330DHCX,
    HC_IMU_BNO085,
} hc_imu_kind_t;

typedef struct {
    hc_imu_kind_t kind;
    bool     mag_present;      /* MMC5983MA ACKed at 0x30            */
    bool     bno085_present;
    uint8_t  imu_addr;
    uint8_t  mag_addr;
    char     whoami_txt[40];
    uint32_t n_imu_read_err;
    uint32_t n_mag_read_err;
    uint32_t n_setreset;
    float    mag_last[3];        /* last field read (uT, mid-scale removed) */
    float    mag_temp_c;         /* MMC5983MA on-chip temperature */
    /* AMR bridge offset, measured by taking the field twice: once after a SET
     * pulse and once after a RESET pulse. A real magnetic field reverses between
     * the two, the bridge offset does not - so the sum/difference separates the
     * sensor's own zero-field error from a field that is actually there. */
    float    bridge_off_uT[3];   /* subtracted from every reading once valid  */
    float    bdiff_uT[3];        /* (M_set - M_reset)/2: the field, no bridge  */
    bool     bridge_valid;
} hc_sensor_stat_t;

/** Create the I2C0 master bus on GPIO4/GPIO5 (speed = CONFIG_HC_I2C_KHZ). */
esp_err_t hc_i2c_bus_init(void);

/** Full 8-bit scan (used by the M1 self test); returns number of devices. */
int hc_i2c_scan(void);

/** Probe + configure the IMU and the magnetometer. */
esp_err_t hc_sensors_init(hc_sensor_stat_t *stat_out);

const hc_sensor_stat_t *hc_sensors_status(void);

/** Re-probe/re-configure ONLY the IMU (or magnetometer) in place, releasing any
 * previous handle first. Used by the 100 Hz sensor task's periodic recovery so
 * a missing IMU never resets a healthy magnetometer and vice versa.
 * Returns ESP_OK if that device is now present and configured. */
esp_err_t hc_imu_reprobe(void);
esp_err_t hc_mag_reprobe(void);

/** 6-axis read. acc in m/s^2, gyro in rad/s (body frame, sensor axes). */
esp_err_t hc_imu_read(float acc[3], float gyro[3]);

/** Magnetometer read in LSB-derived units (see MMC_LSB_NT in imu_mag.c). */
esp_err_t hc_mag_read(float mag[3]);

/**
 * MMC5983MA on-chip SET/RESET pulse: saturates the sense strand twice and
 * cancels sensor offset + remanent magnetisation (SPEC §4).  Called at boot
 * and every HC_MAG_SETRESET_PERIOD_MS.
 */
esp_err_t hc_mag_set_reset(void);

/** Burst-dump the 0x00..0x1F magnetometer register window to the log. */
void hc_mag_reg_dump(void);

#ifdef __cplusplus
}
#endif
