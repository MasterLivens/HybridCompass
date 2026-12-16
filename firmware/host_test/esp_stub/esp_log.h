typedef enum { ESP_LOG_NONE=0, ESP_LOG_ERROR, ESP_LOG_WARN, ESP_LOG_INFO,
               ESP_LOG_DEBUG, ESP_LOG_VERBOSE } esp_log_level_t;
static inline void esp_log_level_set(const char *tag, esp_log_level_t lvl)
{ (void)tag; (void)lvl; }
#pragma once
#include <stdio.h>
#define ESP_LOGI(t, ...) do { printf("I (%s) ", t); printf(__VA_ARGS__); printf("\n"); } while (0)
#define ESP_LOGW(t, ...) do { printf("W (%s) ", t); printf(__VA_ARGS__); printf("\n"); } while (0)
#define ESP_LOGE(t, ...) do { printf("E (%s) ", t); printf(__VA_ARGS__); printf("\n"); } while (0)
#define ESP_LOGD(t, ...) do { } while (0)

#include <stdarg.h>
typedef int (*vprintf_like_t)(const char *, va_list);
static inline vprintf_like_t esp_log_set_vprintf(vprintf_like_t f)
{ (void)f; return NULL; }
