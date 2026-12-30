/**
 * jig_sensor.c — ITR9606 home/zero sensor input.
 */
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "jig_sensor.h"

static const char *TAG = "sensor";
#define SENSOR_GPIO CONFIG_JIG_SENSOR_GPIO
#define SENSOR_DEBOUNCE_US 1500LL

static volatile bool     s_level;
static volatile uint32_t s_edges;
static volatile int64_t  s_last_edge_us;

static void IRAM_ATTR sensor_isr(void *arg)
{
    (void)arg;
    const int64_t now = esp_timer_get_time();
    if (s_last_edge_us && (now - s_last_edge_us) < SENSOR_DEBOUNCE_US) {
        return;
    }
    const int lvl = gpio_get_level((gpio_num_t)SENSOR_GPIO);
    s_level = (lvl != 0);
    s_edges++;
    s_last_edge_us = now;
}

void jig_sensor_init(void)
{
    s_level = false;
    s_edges = 0;
    s_last_edge_us = 0;
#if CONFIG_JIG_SENSOR_GPIO >= 0
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << SENSOR_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    const esp_err_t e = gpio_config(&io);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config(%d) failed: %s", SENSOR_GPIO, esp_err_to_name(e));
        return;
    }
    gpio_install_isr_service(0);   /* ESP_ERR_INVALID_STATE if already installed: fine */
    gpio_isr_handler_add((gpio_num_t)SENSOR_GPIO, sensor_isr, NULL);
    s_level = gpio_get_level((gpio_num_t)SENSOR_GPIO) != 0;
    ESP_LOGI(TAG, "ITR9606 DO on GPIO%d (blocked=HIGH, open=LOW), level=%d",
             SENSOR_GPIO, (int)s_level);
#else
    ESP_LOGW(TAG, "no sensor pin configured (CONFIG_JIG_SENSOR_GPIO=%d)", SENSOR_GPIO);
#endif
}

bool jig_sensor_level(void)
{
    return s_level;
}

uint32_t jig_sensor_edges(void)
{
    return s_edges;
}

int64_t jig_sensor_last_edge_us(void)
{
    return s_last_edge_us;
}

void jig_sensor_clear(void)
{
    s_edges = 0;
    s_last_edge_us = 0;
}
