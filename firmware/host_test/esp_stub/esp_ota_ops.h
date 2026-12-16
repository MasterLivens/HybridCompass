/* Minimal esp_ota_ops stand-in for host_test/ only: declarations, no flash. */
#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
typedef struct { size_t size; uint32_t address; const char *label; } esp_partition_t;
typedef void *esp_ota_handle_t;
typedef enum { ESP_OTA_IMG_UNDEFINED = 0, ESP_OTA_IMG_PENDING_VERIFY } esp_ota_img_states_t;
typedef struct { char version[32]; char idf_ver[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_boot_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start);
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h);
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *buf, size_t n);
esp_err_t esp_ota_end(esp_ota_handle_t h);
esp_err_t esp_ota_abort(esp_ota_handle_t h);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *s);
esp_err_t esp_ota_get_app_description(esp_app_desc_t *d);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
