/* Minimal FreeRTOS event group stand-in for host_test/ only. */
#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"

#define BIT(n) (1UL << (n))

typedef void *EventGroupHandle_t;
typedef uint32_t EventBits_t;

EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits);
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits);
EventBits_t xEventGroupGetBits(EventGroupHandle_t g);
