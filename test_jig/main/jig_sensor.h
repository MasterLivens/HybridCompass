/**
 * jig_sensor.h — ITR9606 slot opto home sensor on a GPIO.
 * Module output: blocked by vane = HIGH, clear = LOW. Internal pull-down keeps
 * an unplugged input at 0 (so homing will time out instead of fake-triggering).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

void     jig_sensor_init(void);
bool     jig_sensor_level(void);          /* true = beam blocked (HIGH)       */
uint32_t jig_sensor_edges(void);          /* debounced edge count             */
int64_t  jig_sensor_last_edge_us(void);   /* 0 = never seen                   */
void     jig_sensor_clear(void);
