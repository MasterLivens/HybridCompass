/**
 * hc_bsp.h — LEDs, boat-supply telemetry, BOOT key, boot-time self info.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HC_KEY_NONE = 0,
    HC_KEY_SHORT,     /* < 1 s  */
    HC_KEY_LONG,      /* >= 3 s -> 3-D magnetometer calibration toggle */
} hc_key_evt_t;

esp_err_t hc_bsp_init(void);

void hc_bsp_led_rtk(bool on);
void hc_bsp_led_hdg(bool on);

/** Call at a fixed rate; debounces GPIO0 and reports press events. */
hc_key_evt_t hc_bsp_key_poll(void);

/** Boat-supply voltage (9..36 V through the 100k/10k divider). */
esp_err_t hc_bsp_adc_init(void);
bool      hc_bsp_read_vin(float *volts);

/** Reset reason, flash/PSRAM sizes, pin audit, angle-math self test. */
void hc_bsp_log_system_info(void);
int  hc_bsp_pin_audit(void);

#ifdef __cplusplus
}
#endif
