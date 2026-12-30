/**
 * jig_motor.c — ZDT X42S closed-loop stepper TTL protocol + poll task.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_motor.h"

static const char *TAG = "motor";

#define MOTOR_ADDR       0x01
#define MOTOR_CKSUM      0x6B
#define MOTOR_UART       ((uart_port_t)CONFIG_JIG_MOTOR_UART_NUM)
#define MOTOR_TX_GPIO    CONFIG_JIG_MOTOR_TX_GPIO
#define MOTOR_RX_GPIO    CONFIG_JIG_MOTOR_RX_GPIO
#define MOTOR_BAUD       CONFIG_JIG_MOTOR_BAUD
#define MOTOR_RX_WAIT_MS 160

static SemaphoreHandle_t s_mtx;
static bool s_started;
static jig_motor_status_t s_st;
static int s_fail_streak;
static bool s_was_online;
static int64_t s_last_err_log_us;

static const char *result_name(uint8_t r)
{
    switch (r) {
    case 0x02: return "OK";
    case 0x12: return "at-zero/limit (no move)";
    case 0x22: return "at-zero/limit (no move)";
    case 0xE2: return "motor rejected params/state (E2)";
    case 0xEE: return "motor rejected frame (EE)";
    case 0x9E: return "homing failed (9E)";
    case 0x9F: return "action complete (9F)";
    default:   return "motor error";
    }
}

static void hex_format(const uint8_t *p, size_t n, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    size_t o = 0;
    if (!n) {
        snprintf(out, cap, "(none)");
        return;
    }
    for (size_t i = 0; i < n && o + 4 < cap; i++) {
        o += (size_t)snprintf(out + o, cap - o, "%02X%s", p[i], (i + 1 < n) ? " " : "");
    }
}

static void set_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_st.last_err, sizeof s_st.last_err, fmt, ap);
    va_end(ap);
    const int64_t now = esp_timer_get_time();
    if (now - s_last_err_log_us > 5000000LL) {
        s_last_err_log_us = now;
        ESP_LOGW(TAG, "%s", s_st.last_err);
    }
}

/* Expected reply length by function code. 4 = ack/error/3A; 8=36; 7=1F; 6=35. */
static int reply_len_for(uint8_t code)
{
    switch (code) {
    case 0x36: return 8;
    case 0x1F: return 7;
    case 0x35: return 6;
    default:   return 4;
    }
}

static bool reply_is_error_frame(uint8_t code, const uint8_t *rx, size_t len)
{
    if (len != 4 || rx[3] != MOTOR_CKSUM) {
        return false;
    }
    if (reply_len_for(code) == 4) {
        return false;             /* ack codes carry result in rx[2] */
    }
    return rx[2] == 0xE2 || rx[2] == 0xEE || rx[2] == 0x9E || rx[2] == 0x9F;
}

/* Requires s_mtx held. Returns ESP_OK if a frame with the requested code arrived. */
static esp_err_t xact_locked(const uint8_t *tx, size_t n, uint8_t expect_code,
                             uint8_t *rx, size_t rxcap, size_t *rxlen,
                             uint32_t timeout_ms)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (rxlen) {
        *rxlen = 0;
    }
    uart_flush_input(MOTOR_UART);
    const int wr = uart_write_bytes(MOTOR_UART, (const char *)tx, n);
    if (wr < 0) {
        s_st.rx_err++;
        set_err("uart_write_bytes failed (%d)", wr);
        return ESP_FAIL;
    }
    const int need = reply_len_for(expect_code);
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    size_t len = 0;
    while (esp_timer_get_time() < deadline) {
        uint8_t b;
        const int r = uart_read_bytes(MOTOR_UART, &b, 1, pdMS_TO_TICKS(5));
        if (r != 1) {
            continue;
        }
        if (len < rxcap) {
            rx[len++] = b;
        }
        if (len >= 4 && rx[0] == MOTOR_ADDR && rx[1] == expect_code &&
            reply_is_error_frame(expect_code, rx, len)) {
            break;
        }
        if ((int)len >= need) {
            break;
        }
    }
    if (rxlen) {
        *rxlen = len;
    }
    hex_format(rx, len, s_st.last_rx_hex, sizeof s_st.last_rx_hex);
    if (len == 0) {
        s_st.timeouts++;
        return ESP_ERR_TIMEOUT;
    }
    if (len < 4 || rx[len - 1] != MOTOR_CKSUM) {
        s_st.rx_err++;
        set_err("bad reply (len=%u): %s", (unsigned)len, s_st.last_rx_hex);
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (rx[0] != MOTOR_ADDR || rx[1] != expect_code) {
        s_st.rx_err++;
        set_err("unexpected reply (code 0x%02X expected 0x%02X): %s",
                rx[1], expect_code, s_st.last_rx_hex);
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

static esp_err_t ack_locked(const uint8_t *tx, size_t n, uint8_t code,
                            char *msg, size_t cap)
{
    uint8_t rx[32];
    size_t len = 0;
    const esp_err_t e = xact_locked(tx, n, code, rx, sizeof rx, &len, MOTOR_RX_WAIT_MS);
    if (e != ESP_OK) {
        set_err("cmd 0x%02X: %s", code, (e == ESP_ERR_TIMEOUT) ? "no reply (timeout)" : "bad reply");
        if (msg) snprintf(msg, cap, "ERR cmd 0x%02X: %s", code, esp_err_to_name(e));
        return e;
    }
    if (len == 4) {
        if (rx[2] != 0x02) {
            set_err("motor code 0x%02X -> 0x%02X (%s)", code, rx[2], result_name(rx[2]));
            if (msg) snprintf(msg, cap, "ERR motor %s (0x%02X)", result_name(rx[2]), rx[2]);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    s_st.last_ok_us = esp_timer_get_time();
    s_st.last_err[0] = '\0';
    return ESP_OK;
}

static esp_err_t read_pos_locked(char *msg, size_t cap)
{
    const uint8_t tx[3] = { MOTOR_ADDR, 0x36, MOTOR_CKSUM };
    uint8_t rx[32];
    size_t len = 0;
    esp_err_t e = xact_locked(tx, sizeof tx, 0x36, rx, sizeof rx, &len, MOTOR_RX_WAIT_MS);
    if (e == ESP_OK && len == 4) {
        set_err("motor refused position read: 0x%02X (%s)", rx[2], result_name(rx[2]));
        if (msg) snprintf(msg, cap, "ERR position read: 0x%02X", rx[2]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (e != ESP_OK || len < 8) {
        if (e == ESP_OK) {
            e = ESP_ERR_INVALID_RESPONSE;
        }
        set_err("position read failed: %s", (e == ESP_ERR_TIMEOUT) ? "no reply" : "bad reply");
        if (msg) snprintf(msg, cap, "ERR position read: %s", esp_err_to_name(e));
        return e;
    }
    const bool neg = (rx[2] != 0);
    const uint32_t raw = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) |
                         ((uint32_t)rx[5] << 8) | (uint32_t)rx[6];
    /* Emm firmware: 0..65535 represents 0..360 deg */
    float deg = (float)raw * 360.0f / 65536.0f;
    if (neg) {
        deg = -deg;
    }
    s_st.pos_neg = neg;
    s_st.pos_raw = raw;
    s_st.pos_motor_deg = deg;
    const float ratio = (g_jcfg.gear_ratio > 0.01f) ? g_jcfg.gear_ratio : 1.0f;
    s_st.pos_deg = deg / ratio;
    s_st.pos_valid = true;
    s_st.last_ok_us = esp_timer_get_time();
    s_st.last_err[0] = '\0';
    if (msg) {
        snprintf(msg, cap, "OK pos raw=%lu neg=%d sign=%s motor=%.2f deg table=%.2f deg",
                 (unsigned long)raw, (int)neg, neg ? "-" : "+",
                 (double)s_st.pos_motor_deg, (double)s_st.pos_deg);
    }
    return ESP_OK;
}

static esp_err_t read_status_locked(char *msg, size_t cap)
{
    const uint8_t tx[3] = { MOTOR_ADDR, 0x3A, MOTOR_CKSUM };
    uint8_t rx[32];
    size_t len = 0;
    const esp_err_t e = xact_locked(tx, sizeof tx, 0x3A, rx, sizeof rx, &len, MOTOR_RX_WAIT_MS);
    if (e != ESP_OK || len < 4) {
        if (msg) snprintf(msg, cap, "ERR status read: %s", esp_err_to_name(e));
        return (e != ESP_OK) ? e : ESP_ERR_INVALID_RESPONSE;
    }
    const uint8_t f = rx[2];
    s_st.flags = f;
    s_st.enabled = (f & 0x01) != 0;
    s_st.reached = (f & 0x02) != 0;
    s_st.stall = (f & 0x0C) != 0;
    s_st.stat_valid = true;
    s_st.last_ok_us = esp_timer_get_time();
    s_st.last_err[0] = '\0';
    if (msg) {
        snprintf(msg, cap, "OK status 0x%02X en=%d reached=%d stall=%d limitL=%d limitR=%d",
                 f, s_st.enabled, s_st.reached, s_st.stall,
                 (f >> 4) & 1, (f >> 5) & 1);
    }
    return ESP_OK;
}

static esp_err_t read_version_locked(char *msg, size_t cap)
{
    const uint8_t tx[3] = { MOTOR_ADDR, 0x1F, MOTOR_CKSUM };
    uint8_t rx[32];
    size_t len = 0;
    const esp_err_t e = xact_locked(tx, sizeof tx, 0x1F, rx, sizeof rx, &len, MOTOR_RX_WAIT_MS);
    if (e != ESP_OK || len < 7) {
        if (msg) snprintf(msg, cap, "ERR version read: %s", esp_err_to_name(e));
        return (e != ESP_OK) ? e : ESP_ERR_INVALID_RESPONSE;
    }
    /* 1F reply is 7 bytes: [addr][1F][FW_hi][FW_lo][HW_ser:type][HW_ver][6B] */
    s_st.fw_ver = ((uint16_t)rx[2] << 8) | rx[3];
    s_st.hw_series = (rx[4] >> 4) & 0x0F;
    s_st.hw_type = rx[4] & 0x0F;
    s_st.hw_ver = rx[5];
    s_st.ver_known = true;
    snprintf(s_st.ver_text, sizeof s_st.ver_text, "FW=%u HW=ser%u/type%u/ver%u",
             (unsigned)s_st.fw_ver, (unsigned)s_st.hw_series,
             (unsigned)s_st.hw_type, (unsigned)s_st.hw_ver);
    s_st.last_ok_us = esp_timer_get_time();
    s_st.last_err[0] = '\0';
    if (msg) {
        snprintf(msg, cap, "OK version %s", s_st.ver_text);
    }
    return ESP_OK;
}

static esp_err_t move_locked(float signed_deg, float rpm, int acc, uint8_t mode,
                             char *msg, size_t cap)
{
    if (mode == 0x01 && signed_deg < 0.0f) {
        if (msg) snprintf(msg, cap, "ERR absolute target must be 0..360 deg");
        return ESP_ERR_INVALID_ARG;
    }
    if (fabsf(signed_deg) > 100000.0f) {
        if (msg) snprintf(msg, cap, "ERR target too large");
        return ESP_ERR_INVALID_ARG;
    }
    const float rp = (rpm > 0.0f) ? rpm : (float)g_jcfg.move_rpm;
    const float rpc = (rp < 1.0f) ? 1.0f : ((rp > 3000.0f) ? 3000.0f : rp);
    int a = (acc < 0) ? (int)g_jcfg.move_acc : acc;
    if (a < 0) a = 0;
    if (a > 255) a = 255;

    const double ratio = (g_jcfg.gear_ratio > 0.01f) ? (double)g_jcfg.gear_ratio : 1.0;
    double pulses_d = fabs((double)signed_deg) / 360.0 *
                      (double)g_jcfg.steps_per_rev * ratio;
    uint32_t pulses = (uint32_t)(pulses_d + 0.5);
    if (pulses > 0xFFFFFFFFu) {
        if (msg) snprintf(msg, cap, "ERR pulse count overflow");
        return ESP_ERR_INVALID_ARG;
    }
    if (fabsf(signed_deg) < 1e-6f) {
        if (msg) snprintf(msg, cap, "OK no move (0 deg)");
        return ESP_OK;
    }
    const bool positive = (signed_deg >= 0.0f);
    /* dir 00 = CW, 01 = CCW; positive table angle is defined as CW unless inverted */
    const uint8_t dir = (positive != g_jcfg.dir_invert) ? 0x00 : 0x01;
    const uint16_t spd = (uint16_t)(rpc + 0.5f);

    const uint8_t tx[13] = {
        MOTOR_ADDR, 0xFD, dir,
        (uint8_t)(spd >> 8), (uint8_t)(spd & 0xFF), (uint8_t)a,
        (uint8_t)(pulses >> 24), (uint8_t)(pulses >> 16),
        (uint8_t)(pulses >> 8), (uint8_t)(pulses & 0xFF),
        mode, 0x00, MOTOR_CKSUM
    };
    const esp_err_t e = ack_locked(tx, sizeof tx, 0xFD, msg, cap);
    if (e != ESP_OK) {
        return e;
    }
    if (msg) {
        snprintf(msg, cap, "OK move %s %.2f deg (%lu pulses, dir=%s, %u RPM, acc=%d, mode=%02X)",
                 positive ? "+" : "-", (double)fabsf(signed_deg), (unsigned long)pulses,
                 dir == 0 ? "CW" : "CCW", (unsigned)spd, a, mode);
    }
    return ESP_OK;
}

static void poll_task(void *arg)
{
    (void)arg;
    int tick = 0;
    for (;;) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        const esp_err_t epos = read_pos_locked(NULL, 0);
        esp_err_t estat = ESP_OK;
        if (++tick >= 5) {
            tick = 0;
            estat = read_status_locked(NULL, 0);
        }
        if (epos == ESP_OK) {
            s_fail_streak = 0;
            s_st.online = true;
        } else {
            s_fail_streak++;
            if (s_fail_streak >= 3) {
                s_st.online = false;
            }
        }
        (void)estat;
        if (s_st.online != s_was_online) {
            s_was_online = s_st.online;
            if (s_st.online) {
                ESP_LOGI(TAG, "motor link UP: %s", s_st.ver_known ? s_st.ver_text : "online");
            } else {
                ESP_LOGW(TAG, "motor link LOST (%s)", s_st.last_err[0] ? s_st.last_err : "no reply");
            }
        }
        xSemaphoreGive(s_mtx);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

esp_err_t jig_motor_init(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutex();
        if (!s_mtx) {
            return ESP_ERR_NO_MEM;
        }
    }
    memset(&s_st, 0, sizeof s_st);
    snprintf(s_st.last_err, sizeof s_st.last_err, "not polled yet");
    snprintf(s_st.last_rx_hex, sizeof s_st.last_rx_hex, "(none)");
    s_st.pos_deg = NAN;
    s_st.pos_motor_deg = NAN;

    const uart_config_t uc = {
        .baud_rate = MOTOR_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t e = uart_driver_install(MOTOR_UART, 1024, 512, 0, NULL, 0);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install(UART%d) failed: %s",
                 (int)MOTOR_UART, esp_err_to_name(e));
        return e;
    }
    e = uart_param_config(MOTOR_UART, &uc);
    if (e == ESP_OK) {
        e = uart_set_pin(MOTOR_UART, MOTOR_TX_GPIO, MOTOR_RX_GPIO,
                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "motor UART config failed: %s", esp_err_to_name(e));
        uart_driver_delete(MOTOR_UART);
        return e;
    }
    s_started = true;
    ESP_LOGI(TAG, "ZDT motor on UART%d TX=GPIO%d RX=GPIO%d @%d 8N1 addr=%d checksum=0x6B",
             (int)MOTOR_UART, MOTOR_TX_GPIO, MOTOR_RX_GPIO, MOTOR_BAUD, MOTOR_ADDR);
    if (xTaskCreatePinnedToCore(poll_task, "motor", 4096, NULL, 5, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "failed to create motor poll task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void jig_motor_status_get(jig_motor_status_t *out)
{
    if (!out) {
        return;
    }
    if (!s_mtx) {
        memset(out, 0, sizeof *out);
        out->pos_deg = NAN;
        out->pos_motor_deg = NAN;
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_mtx);
    if (!isfinite(out->pos_deg)) {
        out->pos_deg = NAN;
        out->pos_motor_deg = NAN;
    }
}

static esp_err_t do_locked(esp_err_t (*fn)(char *, size_t), char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = fn(msg, cap);
    xSemaphoreGive(s_mtx);
    return e;
}

/* Small wrappers so do_locked can call the _locked functions. */
static esp_err_t w_pos(char *m, size_t c)  { return read_pos_locked(m, c); }
static esp_err_t w_stat(char *m, size_t c) { return read_status_locked(m, c); }
static esp_err_t w_ver(char *m, size_t c)  { return read_version_locked(m, c); }

esp_err_t jig_motor_read_pos(char *msg, size_t cap)     { return do_locked(w_pos, msg, cap); }
esp_err_t jig_motor_read_status(char *msg, size_t cap)  { return do_locked(w_stat, msg, cap); }
esp_err_t jig_motor_read_version(char *msg, size_t cap) { return do_locked(w_ver, msg, cap); }

esp_err_t jig_motor_enable(bool en, char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    const uint8_t tx[6] = { MOTOR_ADDR, 0xF3, 0xAB, (uint8_t)(en ? 1 : 0), 0x00, MOTOR_CKSUM };
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = ack_locked(tx, sizeof tx, 0xF3, msg, cap);
    if (e == ESP_OK && msg) {
        snprintf(msg, cap, "OK motor %s", en ? "enabled" : "disabled");
    }
    xSemaphoreGive(s_mtx);
    return e;
}

esp_err_t jig_motor_stop(char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    const uint8_t tx[5] = { MOTOR_ADDR, 0xFE, 0x98, 0x00, MOTOR_CKSUM };
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = ack_locked(tx, sizeof tx, 0xFE, msg, cap);
    if (e == ESP_OK && msg) {
        snprintf(msg, cap, "OK stop (immediate)");
    }
    xSemaphoreGive(s_mtx);
    return e;
}

esp_err_t jig_motor_zero(char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    const uint8_t tx[4] = { MOTOR_ADDR, 0x0A, 0x6D, MOTOR_CKSUM };
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = ack_locked(tx, sizeof tx, 0x0A, msg, cap);
    if (e == ESP_OK && msg) {
        snprintf(msg, cap, "OK position counter zeroed (0A)");
    }
    xSemaphoreGive(s_mtx);
    return e;
}

esp_err_t jig_motor_move_abs(float deg, float rpm, int acc, char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    if (deg < 0.0f || deg > 360.0f) {
        if (msg) snprintf(msg, cap, "ERR absolute target 0..360 deg");
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = move_locked(deg, rpm, acc, 0x01, msg, cap);
    xSemaphoreGive(s_mtx);
    return e;
}

esp_err_t jig_motor_move_rel(float deg, float rpm, int acc, char *msg, size_t cap)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const esp_err_t e = move_locked(deg, rpm, acc, 0x02, msg, cap);
    xSemaphoreGive(s_mtx);
    return e;
}

esp_err_t jig_motor_raw(const uint8_t *tx, size_t n, char *rx_hex, size_t cap,
                        uint32_t wait_ms)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    if (!tx || n == 0 || n > 32) {
        if (rx_hex) snprintf(rx_hex, cap, "ERR raw length 1..32");
        return ESP_ERR_INVALID_ARG;
    }
    if (wait_ms > 2000) wait_ms = 2000;
    uint8_t rx[64];
    size_t len = 0;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    uart_flush_input(MOTOR_UART);
    uart_write_bytes(MOTOR_UART, (const char *)tx, n);
    const int64_t deadline = esp_timer_get_time() + (int64_t)wait_ms * 1000LL;
    int64_t quiet_since = 0;
    while (esp_timer_get_time() < deadline) {
        uint8_t b;
        const int r = uart_read_bytes(MOTOR_UART, &b, 1, pdMS_TO_TICKS(10));
        if (r == 1) {
            if (len < sizeof rx) {
                rx[len++] = b;
            }
            quiet_since = esp_timer_get_time();
        } else if (len && quiet_since && (esp_timer_get_time() - quiet_since) > 60000) {
            break;
        }
    }
    if (len) {
        s_st.last_ok_us = esp_timer_get_time();
        s_st.online = true;
        s_fail_streak = 0;
    }
    hex_format(rx, len, s_st.last_rx_hex, sizeof s_st.last_rx_hex);
    if (rx_hex) {
        hex_format(rx, len, rx_hex, cap);
    }
    ESP_LOGI(TAG, "RAW tx_len=%u rx=%s", (unsigned)n,
             len ? s_st.last_rx_hex : "(none)");
    xSemaphoreGive(s_mtx);
    return ESP_OK;
}
