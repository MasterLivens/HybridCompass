/**
 * hc_bsp.c — board support implementation (SPEC §2 pin map runtime audit).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_board.h"
#include "hc_bsp.h"
#include "hc_cfg.h"
#include "hc_types.h"

static const char *TAG = "bsp";

#if CONFIG_HC_ENABLE_VIN_ADC
static adc_oneshot_unit_handle_t s_adc;
static int s_adc_chan = -1;
#endif
static uint64_t s_key_down_us;
static bool s_key_seen_down;

/* ------------------------------------------------------------------- LEDs */
esp_err_t hc_bsp_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_LED_RTK) | (1ULL << PIN_LED_HDG),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(PIN_LED_RTK, 0);      /* active high (1k series, SPEC §2.2) */
    gpio_set_level(PIN_LED_HDG, 0);

    gpio_config_t kb = {
        .pin_bit_mask = 1ULL << PIN_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,   /* external 10k R5 present too */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&kb));
    return ESP_OK;
}

void hc_bsp_led_rtk(bool on) { gpio_set_level(PIN_LED_RTK, on ? 1 : 0); }
void hc_bsp_led_hdg(bool on) { gpio_set_level(PIN_LED_HDG, on ? 1 : 0); }

hc_key_evt_t hc_bsp_key_poll(void)
{
    const bool pressed = (gpio_get_level(PIN_BOOT) == 0);
    const int64_t now = esp_timer_get_time();

    if (pressed && !s_key_seen_down) {
        s_key_seen_down = true;
        s_key_down_us = now;
        return HC_KEY_NONE;
    }
    if (!pressed && s_key_seen_down) {
        s_key_seen_down = false;
        const uint64_t held_ms = (uint64_t)((now - s_key_down_us) / 1000LL);
        if (held_ms >= 3000) {
            return HC_KEY_LONG;
        }
        if (held_ms >= 50) {
            return HC_KEY_SHORT;
        }
    }
    if (pressed && (uint64_t)((now - s_key_down_us) / 1000LL) >= 3000) {
        s_key_down_us = now;          /* re-arm so one long press = one event */
        return HC_KEY_LONG;
    }
    return HC_KEY_NONE;
}

/* ---------------------------------------------------------- VIN monitoring */
#if CONFIG_HC_ENABLE_VIN_ADC
static bool gpio_to_adc1_chan(int gpio, int *ch)
{
    /* ESP32-S3 ADC1 = GPIO1..GPIO10  (ADC1_CH0..CH9).
     * ADC2 exists on GPIO11..20 but is unusable while Wi-Fi runs, and GPIO38
     * (as drawn on the first schematic rev) has NO ADC function at all. */
    if (gpio < 1 || gpio > 10) {
        return false;
    }
    *ch = gpio - 1;
    return true;
}
#endif

esp_err_t hc_bsp_adc_init(void)
{
#if !CONFIG_HC_ENABLE_VIN_ADC
    ESP_LOGW(TAG, "VIN telemetry disabled in Kconfig (CONFIG_HC_ENABLE_VIN_ADC=n): "
                  "the bench setup has no VIN wired, so nothing is measured.");
    return ESP_OK;
#else
    int ch;
    if (!gpio_to_adc1_chan(PIN_VIN_ADC, &ch)) {
        ESP_LOGE(TAG, "HC_VIN_ADC_GPIO=%d is not an ADC1 pin (ESP32-S3 ADC1 = "
                      "GPIO1..10) — VIN telemetry disabled. Move the divider tap "
                      "to GPIO8 (= ADC1_CH7) and set CONFIG_HC_VIN_ADC_GPIO=8.",
                 PIN_VIN_ADC);
        return ESP_ERR_INVALID_ARG;
    }
    s_adc_chan = ch;

    const adc_oneshot_unit_init_cfg_t uc = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&uc, &s_adc), TAG, "adc unit");

    const adc_oneshot_chan_cfg_t cc = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc, ch, &cc), TAG, "adc chan");
    ESP_LOGI(TAG, "VIN ADC: GPIO%d = ADC1_CH%d, divider %d:%d",
             PIN_VIN_ADC, ch, CONFIG_HC_VIN_DIVIDER_NUM, CONFIG_HC_VIN_DIVIDER_DEN);
    return ESP_OK;
#endif
}

bool hc_bsp_read_vin(float *volts)
{
#if !CONFIG_HC_ENABLE_VIN_ADC
    return false;
#else
    if (!s_adc || s_adc_chan < 0) {
        return false;
    }
    int raw = 0;
    if (adc_oneshot_read(s_adc, s_adc_chan, &raw) != ESP_OK) {
        return false;
    }
    /* 12 dB attenuation: ~3.1 V full scale. A proper adc_cali curve fit is a
     * later refinement; +/-0.3 V is plenty for a battery gauge. */
    const float v_adc = (float)raw * (3.10f / 4095.0f);
    const float v_in = v_adc * ((float)CONFIG_HC_VIN_DIVIDER_NUM +
                                (float)CONFIG_HC_VIN_DIVIDER_DEN)
                       / (float)CONFIG_HC_VIN_DIVIDER_DEN;
    if (!isfinite(v_in)) {
        return false;
    }
    *volts = v_in;
    return true;
#endif
}

/* ------------------------------------------------------------- info / audit */
static const struct {
    const char *name;
    int pin;
} s_pinmap[] = {
    { "I2C_SDA",   PIN_I2C_SDA },
    { "I2C_SCL",   PIN_I2C_SCL },
    { "MAG_INT",   PIN_MAG_INT },
    { "IMU_INT1",  PIN_IMU_INT1 },
    { "SENS_RST",  PIN_SENS_RST },
    { "GNSS1_TX",  PIN_GNSS1_TX },
    { "GNSS1_RX",  PIN_GNSS1_RX },
    { "GNSS1_PPS", PIN_GNSS1_PPS },
    { "GNSS2_TX",  PIN_GNSS2_TX },
    { "GNSS2_RX",  PIN_GNSS2_RX },
    { "GNSS2_PPS", PIN_GNSS2_PPS },
    { "CAN_TX",    PIN_CAN_TX },
    { "CAN_RX",    PIN_CAN_RX },
    { "NMEA_TX",   PIN_NMEA_TX },
    { "NMEA_RX",   PIN_NMEA_RX },
    { "VIN_ADC",   PIN_VIN_ADC },
    { "LED_RTK",   PIN_LED_RTK },
    { "LED_HDG",   PIN_LED_HDG },
    { "BOOT",      PIN_BOOT },
};

int hc_bsp_pin_audit(void)
{
    const int n = (int)(sizeof s_pinmap / sizeof s_pinmap[0]);
    int errors = 0;
    ESP_LOGI(TAG, "--- GPIO map audit ---");
    for (int i = 0; i < n; i++) {
        if (s_pinmap[i].pin < 0) {          /* feature not fitted in this build */
            ESP_LOGI(TAG, "  %-10s ----       (not wired in this build)", s_pinmap[i].name);
            continue;
        }
        ESP_LOGI(TAG, "  %-10s GPIO%-2d%s%s", s_pinmap[i].name, s_pinmap[i].pin,
                 HC_GPIO_IS_RESERVED(s_pinmap[i].pin) ? "  <-- RESERVED (PSRAM)!" : "",
                 HC_GPIO_IS_STRAPPING(s_pinmap[i].pin) ? "  (strapping)" : "");
        if (HC_GPIO_IS_RESERVED(s_pinmap[i].pin)) {
            errors++;
        }
        for (int j = i + 1; j < n; j++) {
            if (s_pinmap[j].pin >= 0 && s_pinmap[i].pin == s_pinmap[j].pin) {
                ESP_LOGE(TAG, "  pin conflict: %s == %s on GPIO%d",
                         s_pinmap[i].name, s_pinmap[j].name, s_pinmap[i].pin);
                errors++;
            }
        }
    }
    return errors;
}

int hc_angles_selftest(void)
{
    int fails = 0;
    if (fabsf(hc_wrap360f(-1.0f) - 359.0f) > 1e-4f) { fails++; }
    if (fabsf(hc_wrap360f(720.5f) - 0.5f) > 1e-3f) { fails++; }
    if (fabsf(hc_ang_diff_deg(0.5f, 359.5f) - 1.0f) > 1e-4f) { fails++; }
    if (fabsf(hc_ang_diff_deg(359.5f, 0.5f) + 1.0f) > 1e-4f) { fails++; }
    if (fabsf(hc_wrap_half(0.6f) + 0.4f) > 1e-5f) { fails++; }
    if (fabsf(hc_wrap_half(-0.6f) - 0.4f) > 1e-5f) { fails++; }
    return fails;
}

/** What reset the board, in words. Worth printing because the answer changes the
 *  diagnosis completely: a brown-out means the supply, a panic means our code. */
static const char *reset_reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_UNKNOWN:    return "unknown";
    case ESP_RST_POWERON:    return "power-on";
    case ESP_RST_EXT:        return "external pin";
    case ESP_RST_SW:         return "software (esp_restart)";
    case ESP_RST_PANIC:      return "panic / exception";
    case ESP_RST_INT_WDT:    return "interrupt watchdog";
    case ESP_RST_TASK_WDT:   return "task watchdog";
    case ESP_RST_WDT:        return "other watchdog";
    case ESP_RST_DEEPSLEEP:  return "wake from deep sleep";
    case ESP_RST_BROWNOUT:   return "BROWN-OUT: the supply sagged";
    case ESP_RST_SDIO:       return "SDIO";
    case ESP_RST_USB:        return "USB";
    case ESP_RST_JTAG:       return "JTAG";
    case ESP_RST_EFUSE:      return "efuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lock-up";
    default:                 return "not in this table";
    }
}

void hc_bsp_log_system_info(void)
{
    const esp_reset_reason_t why = esp_reset_reason();
    ESP_LOGI(TAG, "reset reason: %s (%d)", reset_reason_name(why), (int)why);
    if (why == ESP_RST_BROWNOUT) {
        ESP_LOGE(TAG, "the last reset was a brown-out. This board browns out when the Wi-Fi "
                      "radio starts, which kills a soft-AP a few milliseconds after its first "
                      "beacon (it then looks like the hotspot does not exist). Check that 5 V "
                      "can supply >= 1 A, that the cable is short, and that any second supply "
                      "is really connected to the board's 5 V and not only to the GNSS modules.");
    }
    ESP_LOGI(TAG, "IDF: %s", esp_get_idf_version());
    ESP_LOGI(TAG, "heap internal: %u B free / %u B total",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL));
    const size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    if (psram_total == 0) {
        ESP_LOGE(TAG, "no Octal PSRAM detected — check CONFIG_SPIRAM_MODE_OCT and "
                      "that GPIO35/36/37 are untouched!");
    } else {
        ESP_LOGI(TAG, "PSRAM: %u MB total, %u B free",
                 (unsigned)(psram_total / (1024 * 1024)),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
}
