#pragma once
#include <stdint.h>
#include "esp_err.h"
#define TWAI_FRAME_MAX_LEN 8
typedef enum { TWAI_MODE_NORMAL = 0 } twai_mode_t;
typedef struct {
    uint32_t identifier;
    union {
        struct { uint32_t extd : 1; uint32_t rtr : 1; uint32_t ss : 1; uint32_t self : 1;
                 uint32_t dlc_non_comp : 1; uint32_t reserved : 27; };
        uint32_t flags;
    };
    uint8_t data_length_code;
    uint8_t data[TWAI_FRAME_MAX_LEN];
} twai_message_t;
typedef struct {
    int tx_io_num, rx_io_num, alerts, tx_queue_len, rx_queue_len;
    twai_mode_t mode;
    struct { uint32_t no_tx_own : 1; } flags;
} twai_general_config_t;
typedef struct { uint32_t bitrate; } twai_timing_config_t;
typedef struct { uint32_t acceptance_code, acceptance_mask, mode; } twai_filter_config_t;
#define TWAI_GENERAL_CONFIG_DEFAULT(tx, rx, m) { .tx_io_num = (tx), .rx_io_num = (rx), .mode = (m), .tx_queue_len = 5, .rx_queue_len = 5 }
#define TWAI_TIMING_CONFIG_250KBITS() { .bitrate = 250000 }
#define TWAI_FILTER_CONFIG_ACCEPT_ALL() { .acceptance_code = 0, .acceptance_mask = 0 }
esp_err_t twai_driver_install(const twai_general_config_t *g, const twai_timing_config_t *t,
                              const twai_filter_config_t *f);
esp_err_t twai_start(void);
esp_err_t twai_transmit(const twai_message_t *m, uint32_t ticks);
esp_err_t twai_receive(twai_message_t *m, uint32_t ticks);
