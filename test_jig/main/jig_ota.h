/**
 * jig_ota.h — over-the-air firmware update (no cable, ever again).
 *
 * /ota streams a raw .bin into the inactive app slot; a corrupt upload fails
 * esp_ota_end() and leaves the running image untouched. With
 * CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE the new image boots PENDING and
 * jig_ota_boot_ok() marks it valid once the app has finished coming up -
 * an image that crashes on boot reverts to the previous one by itself.
 */
#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

/** Stream req->body into the update slot, validate, select it, answer, reboot.
 *  Designed for: fetch('/ota',{method:'POST', body:file}) */
esp_err_t jig_ota_handle_upload(httpd_req_t *req);

/** Call once from app_main after bring-up: cancels rollback of a pending image. */
void jig_ota_boot_ok(void);

/** One-line human description for 'ID' / status.json. */
void jig_ota_report(char *out, size_t cap);
