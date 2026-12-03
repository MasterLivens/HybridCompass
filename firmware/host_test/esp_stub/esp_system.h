#pragma once
typedef enum { ESP_RST_UNKNOWN = 0, ESP_RST_POWERON, ESP_RST_PANIC } esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
const char *esp_get_idf_version(void);

void esp_restart(void);
