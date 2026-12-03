#pragma once
#include <stdint.h>
typedef void *TaskHandle_t;

/* Bit masks normally provided by portmacro.h. */
#define BIT0  (1UL << 0)
#define BIT1  (1UL << 1)
#define BIT2  (1UL << 2)
#define BIT3  (1UL << 3)
#define BIT4  (1UL << 4)
#define BIT5  (1UL << 5)
#define BIT6  (1UL << 6)
#define BIT7  (1UL << 7)
#define BIT8  (1UL << 8)
#define BIT9  (1UL << 9)
#define BIT10 (1UL << 10)
#define BIT11 (1UL << 11)
#define BIT12 (1UL << 12)
#define BIT13 (1UL << 13)
#define BIT14 (1UL << 14)
#define BIT15 (1UL << 15)
#define BIT16 (1UL << 16)
#define BIT17 (1UL << 17)
#define BIT18 (1UL << 18)
#define BIT19 (1UL << 19)
#define BIT20 (1UL << 20)
#define BIT21 (1UL << 21)
#define BIT22 (1UL << 22)
#define BIT23 (1UL << 23)
typedef uint32_t TickType_t;
#define portMAX_DELAY 0xFFFFFFFFu
#include "freertos/task.h"
