/**
 * main.c — ESP32-S3 independent test-jig controller for the compass turntable.
 *
 * First-stage firmware: remote Web debugging only.  After the single USB flash
 * the board is reachable over Wi-Fi (STA LivensOffice2 + fallback soft-AP
 * 192.168.4.1) and every future change is delivered through the Web OTA page.
 */
#include <stdio.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_compass.h"
#include "jig_log.h"
#include "jig_motor.h"
#include "jig_ota.h"
#include "jig_sensor.h"
#include "jig_web.h"
#include "jig_wifi.h"

static const char *TAG = "jig";

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    jig_cfg_load();
    jig_log_capture_init(CONFIG_JIG_LOG_RING_KB);

    ESP_LOGI(TAG, "==========================================================");
    ESP_LOGI(TAG, " ESP32-S3 Test Jig controller (WDT remote Web debug build) ");
    ESP_LOGI(TAG, "==========================================================");
    ESP_LOGI(TAG, "pins: motor UART%d TX=GPIO%d RX=GPIO%d @%d | sensor DO=GPIO%d",
             CONFIG_JIG_MOTOR_UART_NUM, CONFIG_JIG_MOTOR_TX_GPIO,
             CONFIG_JIG_MOTOR_RX_GPIO, CONFIG_JIG_MOTOR_BAUD,
             CONFIG_JIG_SENSOR_GPIO);

    jig_sensor_init();
    if (jig_motor_init() != ESP_OK) {
        ESP_LOGE(TAG, "motor UART init failed - Web will still run, check pins/config");
    }
    if (jig_wifi_init() != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed - Web UI may be unreachable");
    }
    jig_compass_start();
    if (jig_web_start() != ESP_OK) {
        ESP_LOGE(TAG, "Web server failed to start");
    }

    /* Bring-up passed: cancel rollback of a PENDING OTA image. */
    jig_ota_boot_ok();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        jig_wifi_status_t w;
        jig_wifi_status(&w);
        jig_motor_status_t m;
        jig_motor_status_get(&m);
        const int64_t le = jig_sensor_last_edge_us();
        ESP_LOGI(TAG,
                 "STAT up=%llds sta=%s ip=%s rssi=%d ap=%s | motor=%s pos=%.2fdeg flags=0x%02X | "
                 "sensor=%s edges=%lu %s | heap=%u",
                 (long long)(esp_timer_get_time() / 1000000LL),
                 w.sta_connected ? "UP" : "DOWN", w.sta_ip, w.rssi, w.ap_ip,
                 m.online ? "ONLINE" : "OFFLINE",
                 m.pos_valid ? (double)m.pos_deg : 0.0, (unsigned)m.flags,
                 jig_sensor_level() ? "BLOCKED" : "open",
                 (unsigned long)jig_sensor_edges(),
                 le ? "edge_seen" : "no_edge_yet",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
}
