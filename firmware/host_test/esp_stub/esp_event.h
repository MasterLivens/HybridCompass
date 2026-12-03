/* Minimal esp_event.h stand-in for host_test/ only. */
#pragma once
#include "esp_err.h"
#include <stdint.h>

typedef const void *esp_event_base_t;
/* In IDF this is 'extern const esp_event_base_t NAME;' - keep the stub strict. */
#define ESP_EVENT_DECLARE_BASE(e) extern const esp_event_base_t e
#define ESP_EVENT_ANY_ID (-1)

esp_err_t esp_event_loop_create_default(void);
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
                                              void (*fn)(void *, esp_event_base_t,
                                                         int32_t, void *),
                                              void *arg, void **instance);
