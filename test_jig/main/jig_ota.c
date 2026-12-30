/* jig_ota.c - see jig_ota.h. The point of this file is that the device can be
 * updated (and un-bricked) with the USB cable put away. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "sdkconfig.h"

#include "jig_ota.h"

static const char *TAG = "ota";

#define OTA_MAX ((size_t)0x1D0000)       /* one ota slot in partitions.csv */

static void reboot_timer_cb(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "rebooting into the freshly written slot");
    esp_restart();
}

esp_err_t jig_ota_handle_upload(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > OTA_MAX) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "bad length (1..1.8 MB)");
        return ESP_FAIL;
    }
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    if (!run || !next) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "no free OTA slot (single-app partition table?)");
        return ESP_FAIL;
    }
    esp_ota_handle_t h;
    esp_err_t e = esp_ota_begin(next, req->content_len, &h);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "ota_begin(%s, %u B) failed: %s", next->label,
                 (unsigned)req->content_len, esp_err_to_name(e));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota_begin failed");
        return ESP_FAIL;
    }
    char *buf = malloc(4096);
    if (!buf) {
        esp_ota_abort(h);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }
    size_t got = 0;
    ESP_LOGW(TAG, "OTA in progress: %u bytes into %s - do not power off",
             (unsigned)req->content_len, next->label);
    while (got < req->content_len) {
        const int n = httpd_req_recv(req, buf,
                                     (int)(req->content_len - got < 4096
                                               ? req->content_len - got
                                               : 4096));
        if (n <= 0) {
            esp_ota_abort(h);
            free(buf);
            ESP_LOGE(TAG, "upload aborted at %u/%u B (%s)", (unsigned)got,
                     (unsigned)req->content_len,
                     n == HTTPD_SOCK_ERR_TIMEOUT ? "timeout" : "recv error");
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                "upload interrupted - running firmware unchanged");
            return ESP_FAIL;
        }
        e = esp_ota_write(h, buf, (size_t)n);
        if (e != ESP_OK) {
            esp_ota_abort(h);
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
            return ESP_FAIL;
        }
        got += (size_t)n;
    }
    free(buf);
    e = esp_ota_end(h);            /* image magic + checksum + sha: garbage dies here */
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "ota_end failed (%s) - slot NOT selected", esp_err_to_name(e));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "image invalid - running firmware unchanged");
        return ESP_FAIL;
    }
    e = esp_ota_set_boot_partition(next);
    if (e != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "slot select failed");
        return ESP_FAIL;
    }
    httpd_resp_sendstr(req, "OK rebooting into new firmware (rollback armed)");
    ESP_LOGW(TAG, "new image staged in %s; rebooting in 1 s", next->label);
    esp_timer_handle_t t;
    static const esp_timer_create_args_t ta = { .callback = reboot_timer_cb,
                                                .name = "ota_rst" };
    if (esp_timer_create(&ta, &t) == ESP_OK) {
        esp_timer_start_once(t, 1000000);
    } else {
        esp_restart();
    }
    return ESP_OK;
}

void jig_ota_boot_ok(void)
{
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    const esp_err_t se = run ? esp_ota_get_state_partition(run, &st) : ESP_FAIL;
    ESP_LOGW(TAG, "boot_ok: slot=%s state_query=%s state=%d",
             run ? run->label : "?", esp_err_to_name(se), (int)st);
    if (se == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        const esp_app_desc_t *d = esp_app_get_description();
        ESP_LOGW(TAG, "image '%s' booted and passed bring-up - rollback cancelled",
                 d ? d->version : "?");
        const esp_err_t me = esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW(TAG, "rollback cancel: %s", esp_err_to_name(me));
    }
#endif
}

void jig_ota_report(char *out, size_t cap)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    snprintf(out, cap, "slot=%s boot=%s",
             run ? run->label : "?", boot ? boot->label : "?");
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    if (run) {
        esp_ota_img_states_t st;
        if (esp_ota_get_state_partition(run, &st) == ESP_OK
            && st == ESP_OTA_IMG_PENDING_VERIFY) {
            strncat(out, " PENDING(rollback armed)", cap - strlen(out) - 1);
        }
    }
#endif
}
