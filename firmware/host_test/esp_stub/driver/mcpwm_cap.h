#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef void *mcpwm_cap_timer_handle_t;
typedef void *mcpwm_cap_channel_handle_t;
typedef enum { MCPWM_CAPTURE_CLK_SRC_DEFAULT = 0 } mcpwm_capture_clock_source_t;
typedef struct { int group_id; mcpwm_capture_clock_source_t clk_src; uint32_t resolution_hz; } mcpwm_capture_timer_config_t;
typedef struct {
    int gpio_num;
    int intr_priority;
    uint32_t prescale;
    struct {
        uint32_t pos_edge; uint32_t neg_edge; uint32_t pull_up; uint32_t pull_down;
        uint32_t invert_cap_signal; uint32_t io_loop_back; uint32_t keep_io_conf_at_exit;
    } flags;
} mcpwm_capture_channel_config_t;
typedef struct { uint32_t cap_value; uint32_t cap_edge; } mcpwm_capture_event_data_t;
typedef bool (*mcpwm_capture_event_cb_t)(mcpwm_cap_channel_handle_t ch,
                                         const mcpwm_capture_event_data_t *edata, void *ctx);
typedef struct { mcpwm_capture_event_cb_t on_cap; } mcpwm_capture_event_callbacks_t;
esp_err_t mcpwm_new_capture_timer(const mcpwm_capture_timer_config_t *c, mcpwm_cap_timer_handle_t *ret);
esp_err_t mcpwm_new_capture_channel(mcpwm_cap_timer_handle_t t, const mcpwm_capture_channel_config_t *c,
                                    mcpwm_cap_channel_handle_t *ret);
esp_err_t mcpwm_capture_channel_register_event_callbacks(mcpwm_cap_channel_handle_t ch,
                                                         const mcpwm_capture_event_callbacks_t *cbs, void *ctx);
esp_err_t mcpwm_capture_channel_enable(mcpwm_cap_channel_handle_t ch);
esp_err_t mcpwm_capture_timer_enable(mcpwm_cap_timer_handle_t t);
esp_err_t mcpwm_capture_timer_start(mcpwm_cap_timer_handle_t t);
esp_err_t mcpwm_capture_timer_get_resolution(mcpwm_cap_timer_handle_t t, uint32_t *out);
