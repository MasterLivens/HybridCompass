/**
 * jig_compass.c — lightweight HTTP poller for the compass /status.json.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_compass.h"

static const char *TAG = "compass";

static SemaphoreHandle_t s_mtx;
static jig_compass_state_t s_st;
static bool s_started;
static int64_t s_last_warn_us;

static const char *json_after(const char *buf, const char *key)
{
    char pat[40];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(buf, pat);
    if (!p) {
        return NULL;
    }
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static bool json_num(const char *buf, const char *key, float *out)
{
    const char *p = json_after(buf, key);
    if (!p || strncmp(p, "null", 4) == 0) {
        return false;
    }
    char *end = NULL;
    const float v = strtof(p, &end);
    if (end == p || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool json_bool(const char *buf, const char *key)
{
    const char *p = json_after(buf, key);
    return p && strncmp(p, "true", 4) == 0;
}

static void json_str(const char *buf, const char *key, char *out, size_t cap)
{
    if (out && cap) out[0] = '\0';
    const char *p = json_after(buf, key);
    if (!p || *p != '"' || !out || cap == 0) {
        return;
    }
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        out[i++] = *p++;
    }
    out[i] = '\0';
}

static bool fetch_status(const char *host, char *buf, size_t cap)
{
    char url[128];
    snprintf(url, sizeof url, "http://%s/status.json", host);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 700,
        .disable_auto_redirect = false,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        return false;
    }
    bool ok = false;
    if (esp_http_client_open(cl, 0) == ESP_OK) {
        (void)esp_http_client_fetch_headers(cl);
        const int code = esp_http_client_get_status_code(cl);
        size_t total = 0;
        while (total + 1 < cap) {
            const int r = esp_http_client_read(cl, buf + total, (int)(cap - 1 - total));
            if (r <= 0) {
                break;
            }
            total += (size_t)r;
        }
        buf[total] = '\0';
        ok = (code == 200 && total > 2);
    }
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    return ok;
}

static void compass_task(void *arg)
{
    (void)arg;
    char buf[2816];
    char host[40];
    for (;;) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        snprintf(host, sizeof host, "%s", g_jcfg.compass_host);
        xSemaphoreGive(s_mtx);

        if (host[0] == '\0') {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_st.online = false;
            snprintf(s_st.last_err, sizeof s_st.last_err, "compass host not configured");
            xSemaphoreGive(s_mtx);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        const bool ok = fetch_status(host, buf, sizeof buf);
        const int64_t now = esp_timer_get_time();
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        snprintf(s_st.host, sizeof s_st.host, "%s", host);
        if (ok) {
            s_st.polls_ok++;
            s_st.online = true;
            s_st.ts_us = now;
            s_st.valid = json_bool(buf, "valid");
            s_st.fix = json_bool(buf, "fix");
            s_st.has_fix = true;
            {
                float q = 0.0f;
                if (json_num(buf, "qual", &q)) {
                    s_st.qual = (int)(q + 0.5f);
                    s_st.has_qual = true;
                } else {
                    s_st.has_qual = false;
                }
                float v = 0.0f;
                s_st.has_bl = json_num(buf, "bl", &v);
                if (s_st.has_bl) s_st.bl_m = v;
                s_st.has_acc = json_num(buf, "acc", &v);
                if (s_st.has_acc) s_st.acc_deg = v;
            }
            s_st.has_mag  = json_num(buf, "hdg_mag", &s_st.hdg_mag);
            s_st.has_true = json_num(buf, "hdg_true", &s_st.hdg_true);
            s_st.has_cal  = json_num(buf, "magcalhd", &s_st.magcalhd);
            s_st.has_raw  = json_num(buf, "maghdg", &s_st.maghdg);
            s_st.has_roll = json_num(buf, "roll", &s_st.roll_deg);
            s_st.has_pitch= json_num(buf, "pitch", &s_st.pitch_deg);
            s_st.has_rot  = json_num(buf, "rot", &s_st.rot_dps);
            s_st.has_b    = json_num(buf, "B", &s_st.b_uT);
            s_st.has_magvec = json_num(buf, "magx", &s_st.magx_uT) &&
                              json_num(buf, "magy", &s_st.magy_uT) &&
                              json_num(buf, "magz", &s_st.magz_uT);
            json_str(buf, "src", s_st.src, sizeof s_st.src);
            json_str(buf, "magcal", s_st.magcal, sizeof s_st.magcal);
            s_st.last_err[0] = '\0';
        } else {
            s_st.polls_err++;
            const bool was_online = s_st.online;
            if (now - s_st.ts_us > 1500000LL) {
                s_st.online = false;
            }
            snprintf(s_st.last_err, sizeof s_st.last_err, "poll failed (%s)", host);
            if (was_online && now - s_last_warn_us > 5000000LL) {
                s_last_warn_us = now;
                ESP_LOGW(TAG, "compass link lost (%s:%s)", host, s_st.last_err);
            }
        }
        xSemaphoreGive(s_mtx);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void jig_compass_start(void)
{
    if (s_started) return;
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutex();
        if (!s_mtx) return;
    }
    memset(&s_st, 0, sizeof s_st);
    s_st.hdg_mag = NAN;
    s_st.hdg_true = NAN;
    s_st.magcalhd = NAN;
    s_st.maghdg = NAN;
    s_st.roll_deg = s_st.pitch_deg = s_st.rot_dps = s_st.b_uT = NAN;
    s_st.magx_uT = s_st.magy_uT = s_st.magz_uT = NAN;
    s_st.ts_us = 0;
    s_started = true;
    xTaskCreatePinnedToCore(compass_task, "compass", 6144, NULL, 4, NULL, 0);
}

void jig_compass_set_host(const char *host)
{
    if (!host) return;
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    snprintf(s_st.host, sizeof s_st.host, "%s", host);
    s_st.ts_us = 0;
    s_st.online = false;
    xSemaphoreGive(s_mtx);
}

void jig_compass_status(jig_compass_state_t *out)
{
    if (!out) return;
    if (!s_mtx) {
        memset(out, 0, sizeof *out);
        out->hdg_mag = out->hdg_true = out->magcalhd = out->maghdg = NAN;
        out->roll_deg = out->pitch_deg = out->rot_dps = out->b_uT = NAN;
        out->magx_uT = out->magy_uT = out->magz_uT = NAN;
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_st;
    const int64_t now = esp_timer_get_time();
    if (out->online && out->ts_us && (now - out->ts_us) > 1500000LL) {
        out->online = false;
    }
    xSemaphoreGive(s_mtx);
}
