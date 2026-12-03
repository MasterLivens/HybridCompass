#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define pdPASS 1
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t t);
void vTaskDelayUntil(TickType_t *prev, TickType_t inc);
/* FreeRTOS: least free stack (in words) ever seen by this task. */
unsigned uxTaskGetStackHighWaterMark(void *task);
typedef void (*TaskFunction_t)(void *);
int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack,
                            void *arg, unsigned prio, TaskHandle_t *handle, int core);
void vTaskDelete(TaskHandle_t h);
void vTaskSuspend(TaskHandle_t h);
