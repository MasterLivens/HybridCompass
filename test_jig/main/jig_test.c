/**
 * jig_test.c — stepped magnetic heading sweep against the motor angle.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "jig_cfg.h"
#include "jig_compass.h"
#include "jig_motor.h"
#include "jig_test.h"

static const char *TAG = "test";

typedef struct {
    int   idx;
    float target_deg;
    float motor_pos, motor_delta;
    float mag_avg, mag_delta, mag_err;
    float true_avg, true_delta, true_err;
    int   n_mag, n_true;
    bool  valid;
} test_row_t;

static SemaphoreHandle_t s_lock;
static volatile bool s_stop;
static bool s_task_up;
static jig_test_status_t s_st;
static test_row_t s_rows[JIG_TEST_MAX_ROWS];

static float wrap180f(float d)
{
    d = fmodf(d + 180.0f, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return d - 180.0f;
}

static float wrap360f(float d)
{
    d = fmodf(d, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return d;
}

static void test_msg(const char *fmt, ...)
{
    char tmp[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_st.msg, sizeof s_st.msg, "%s", tmp);
    xSemaphoreGive(s_lock);
}

static void test_progress(int idx, int total, const char *fmt, ...)
{
    char tmp[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.idx = idx;
    s_st.total = total;
    snprintf(s_st.msg, sizeof s_st.msg, "%s", tmp);
    xSemaphoreGive(s_lock);
}

static int move_timeout_ms(float table_deg, float rpm)
{
    const double ratio = (g_jcfg.gear_ratio > 0.01f) ? (double)g_jcfg.gear_ratio : 6.0;
    const double motor_deg = fabs((double)table_deg) * ratio;
    const double r = (rpm > 0.5f) ? (double)rpm : 10.0;
    const double sec = motor_deg / 360.0 / r * 60.0;
    int ms = (int)(sec * 1000.0 * 1.7 + 3000.0);
    if (ms < 5000) ms = 5000;
    if (ms > 45000) ms = 45000;
    return ms;
}

static bool move_rel_wait(float deg, float rpm, float settle_s)
{
    char m[192];
    const esp_err_t e = jig_motor_move_rel(deg, rpm, (int)g_jcfg.move_acc, m, sizeof m);
    if (e != ESP_OK) {
        test_msg("move failed: %s", m);
        return false;
    }
    const int timeout_ms = move_timeout_ms(deg, rpm);
    /* Let the command take effect in the motor's status register first. */
    vTaskDelay(pdMS_TO_TICKS(250));
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    for (;;) {
        if (s_stop) {
            return false;
        }
        char tmp[192];
        const esp_err_t se = jig_motor_read_status(tmp, sizeof tmp);
        jig_motor_status_t st;
        jig_motor_status_get(&st);
        if (se == ESP_OK && st.reached) {
            break;
        }
        if (esp_timer_get_time() > deadline) {
            test_msg("motor did not reach target in %d ms", timeout_ms);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(90));
    }
    if (settle_s < 0.0f) settle_s = 0.0f;
    if (settle_s > 30.0f) settle_s = 30.0f;
    vTaskDelay(pdMS_TO_TICKS((int)(settle_s * 1000.0f)));   /* mechanical settle */
    return true;
}

static bool read_motor_pos(float *pos)
{
    char tmp[192];
    const esp_err_t e = jig_motor_read_pos(tmp, sizeof tmp);
    jig_motor_status_t st;
    jig_motor_status_get(&st);
    if (e != ESP_OK || !st.pos_valid || !isfinite(st.pos_deg)) {
        return false;
    }
    *pos = st.pos_deg;
    return true;
}

typedef struct {
    float mag_avg, true_avg;
    int   n_mag, n_true;
} sample_t;

static void sample_dwell(float dwell_s, bool need_mag, sample_t *out)
{
    memset(out, 0, sizeof *out);
    out->mag_avg = NAN;
    out->true_avg = NAN;
    double ms = 0, mc = 0, ts = 0, tc = 0;
    int64_t last_ts = 0;
    const int64_t start = esp_timer_get_time();
    const int64_t end = start + (int64_t)(dwell_s * 1000000.0f);
    const int64_t hard_end = end + 3000000LL;   /* retry window for lost polls */
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const int got = need_mag ? out->n_mag : out->n_true;
        if (s_stop) break;
        if (now >= end && (got >= 3 || now >= hard_end)) break;
        jig_compass_state_t c;
        jig_compass_status(&c);
        if (c.online && c.ts_us && c.ts_us != last_ts) {
            last_ts = c.ts_us;
            if (c.valid) {
                if (c.has_mag && isfinite(c.hdg_mag)) {
                    const double a = (double)c.hdg_mag * M_PI / 180.0;
                    ms += sin(a); mc += cos(a); out->n_mag++;
                }
                if (c.has_true && isfinite(c.hdg_true)) {
                    const double a = (double)c.hdg_true * M_PI / 180.0;
                    ts += sin(a); tc += cos(a); out->n_true++;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(70));
    }
    if (out->n_mag) {
        out->mag_avg = wrap360f((float)(atan2(ms, mc) * 180.0 / M_PI));
    }
    if (out->n_true) {
        out->true_avg = wrap360f((float)(atan2(ts, tc) * 180.0 / M_PI));
    }
}

static void run_test(const char *kind, float step, float dwell_s, float rpm, float settle_s)
{
    const int total = (int)(360.0f / step + 0.5f);
    const bool use_mag = (strcasecmp(kind, "MAG") == 0);
    float ref_motor = NAN, ref_mag = NAN, ref_true = NAN;
    double sum_m2 = 0, sum_t2 = 0;
    float max_m = 0, max_t = 0;
    int cnt_m = 0, cnt_t = 0;
    bool ok = true;

    test_progress(0, total, "start %s sweep step=%.1f dwell=%.1fs rpm=%.1f",
                  kind, (double)step, (double)dwell_s, (double)rpm);

    for (int i = 0; i < total && ok; i++) {
        if (s_stop) { ok = false; break; }
        if (i > 0) {
            test_progress(i, total, "move +%.1f deg -> index %d/%d", (double)step, i + 1, total);
            if (!move_rel_wait(step, rpm, settle_s)) {
                ok = false;
                break;
            }
        }
        test_progress(i, total, "dwell %d/%d, sampling %.1fs", i + 1, total, (double)dwell_s);
        sample_t smp;
        sample_dwell(dwell_s, use_mag, &smp);
        if (s_stop) { ok = false; break; }
        float pos = NAN;
        if (!read_motor_pos(&pos)) {
            test_msg("motor position read failed at index %d", i);
            ok = false;
            break;
        }

        test_row_t row;
        memset(&row, 0, sizeof row);
        row.idx = i;
        row.target_deg = (float)i * step;
        row.motor_pos = pos;
        row.mag_avg = smp.mag_avg;
        row.true_avg = smp.true_avg;
        row.n_mag = smp.n_mag;
        row.n_true = smp.n_true;
        if (i == 0) {
            ref_motor = pos;
            if (smp.n_mag) ref_mag = smp.mag_avg;
            if (smp.n_true) ref_true = smp.true_avg;
            row.motor_delta = 0.0f;
            row.mag_delta = (smp.n_mag && isfinite(ref_mag)) ? 0.0f : NAN;
            row.true_delta = (smp.n_true && isfinite(ref_true)) ? 0.0f : NAN;
            row.mag_err = row.mag_delta;
            row.true_err = row.true_delta;
            row.valid = use_mag ? (smp.n_mag > 0) : (smp.n_true > 0);
        } else {
            row.motor_delta = wrap180f(pos - ref_motor);
            row.mag_delta = (smp.n_mag && isfinite(ref_mag))
                            ? wrap180f(smp.mag_avg - ref_mag) : NAN;
            row.true_delta = (smp.n_true && isfinite(ref_true))
                             ? wrap180f(smp.true_avg - ref_true) : NAN;
            row.mag_err = isfinite(row.mag_delta)
                          ? wrap180f(row.mag_delta - row.motor_delta) : NAN;
            row.true_err = isfinite(row.true_delta)
                           ? wrap180f(row.true_delta - row.motor_delta) : NAN;
            row.valid = use_mag ? isfinite(row.mag_err) : isfinite(row.true_err);
        }
        if (row.valid) {
            if (use_mag) {
                sum_m2 += (double)row.mag_err * row.mag_err;
                if (fabsf(row.mag_err) > max_m) max_m = fabsf(row.mag_err);
                cnt_m++;
            } else {
                sum_t2 += (double)row.true_err * row.true_err;
                if (fabsf(row.true_err) > max_t) max_t = fabsf(row.true_err);
                cnt_t++;
            }
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_st.rows < JIG_TEST_MAX_ROWS) {
            s_rows[s_st.rows++] = row;
        }
        xSemaphoreGive(s_lock);
    }

    if (ok && !s_stop) {
        test_msg("returning to start");
        const float back = -step * (float)(total - 1);
        if (!move_rel_wait(back, rpm, settle_s)) {
            ok = false;
        }
    }

    if (!ok || s_stop) {
        char m[192];
        (void)jig_motor_stop(m, sizeof m);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.aborted = (!ok);
    s_st.done = true;
    s_st.running = false;
    if (cnt_m) {
        s_st.rms_mag = (float)sqrt(sum_m2 / cnt_m);
        s_st.max_mag = max_m;
        s_st.have_mag_stats = true;
    }
    if (cnt_t) {
        s_st.rms_true = (float)sqrt(sum_t2 / cnt_t);
        s_st.max_true = max_t;
        s_st.have_true_stats = true;
    }
    if (ok && !s_stop) {
        if (use_mag) {
            snprintf(s_st.msg, sizeof s_st.msg, "DONE %s: %d pts, MAG RMS=%.2f deg, max=%.2f deg",
                     kind, cnt_m, (double)s_st.rms_mag, (double)s_st.max_mag);
        } else {
            snprintf(s_st.msg, sizeof s_st.msg, "DONE %s: %d pts, TRUE RMS=%.2f deg, max=%.2f deg",
                     kind, cnt_t, (double)s_st.rms_true, (double)s_st.max_true);
        }
    } else {
        snprintf(s_st.msg, sizeof s_st.msg, "ABORTED at index %d/%d", s_st.idx + 1, s_st.total);
    }
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s", s_st.msg);
}

static void test_task(void *arg)
{
    (void)arg;
    char kind[8];
    float step, dwell, rpm, settle;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(kind, sizeof kind, "%s", s_st.kind);
    step = s_st.step_deg;
    dwell = s_st.dwell_s;
    rpm = s_st.rpm;
    settle = s_st.settle_s;
    xSemaphoreGive(s_lock);

    run_test(kind, step, dwell, rpm, settle);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_task_up = false;
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

void jig_test_init_lock(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
}

esp_err_t jig_test_start(const char *kind, float step_deg, float dwell_s,
                         float rpm, float settle_s, char *msg, size_t cap)
{
    jig_test_init_lock();
    if (!s_lock) return ESP_ERR_NO_MEM;
    if (!kind || !*kind) kind = "MAG";
    if (strcasecmp(kind, "MAG") != 0 && strcasecmp(kind, "GNSS") != 0 &&
        strcasecmp(kind, "INTEG") != 0) {
        if (msg) snprintf(msg, cap, "ERR kind must be MAG|GNSS|INTEG");
        return ESP_ERR_INVALID_ARG;
    }
    if (step_deg < 5.0f || step_deg > 90.0f || !isfinite(step_deg)) {
        if (msg) snprintf(msg, cap, "ERR STEP 5..90 deg");
        return ESP_ERR_INVALID_ARG;
    }
    const int total = (int)(360.0f / step_deg + 0.5f);
    if (total < 4 || total > JIG_TEST_MAX_ROWS) {
        if (msg) snprintf(msg, cap, "ERR too many steps (%d)", total);
        return ESP_ERR_INVALID_ARG;
    }
    if (dwell_s < 0.3f || dwell_s > 15.0f || !isfinite(dwell_s)) {
        if (msg) snprintf(msg, cap, "ERR DWELL 0.3..15 s");
        return ESP_ERR_INVALID_ARG;
    }
    if (rpm < 1.0f || rpm > 120.0f || !isfinite(rpm)) {
        if (msg) snprintf(msg, cap, "ERR RPM 1..120");
        return ESP_ERR_INVALID_ARG;
    }
    if (settle_s < 0.0f || settle_s > 30.0f || !isfinite(settle_s)) {
        if (msg) snprintf(msg, cap, "ERR SETTLE 0..30 s");
        return ESP_ERR_INVALID_ARG;
    }

    jig_motor_status_t m;
    jig_motor_status_get(&m);
    if (!m.online) {
        if (msg) snprintf(msg, cap, "ERR motor offline");
        return ESP_ERR_INVALID_STATE;
    }
    jig_compass_state_t c;
    jig_compass_status(&c);
    if (!c.online) {
        if (msg) snprintf(msg, cap, "ERR compass link offline (%s)", c.last_err);
        return ESP_ERR_INVALID_STATE;
    }
    if (strcasecmp(kind, "MAG") == 0 && !c.has_mag) {
        if (msg) snprintf(msg, cap, "ERR compass hdg_mag is null (valid=%d src=%s)",
                          c.valid, c.src);
        return ESP_ERR_INVALID_STATE;
    }
    if (strcasecmp(kind, "MAG") != 0 && !c.has_true) {
        if (msg) snprintf(msg, cap, "ERR compass hdg_true is null (valid=%d src=%s)",
                          c.valid, c.src);
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_st.running) {
        xSemaphoreGive(s_lock);
        if (msg) snprintf(msg, cap, "ERR test already running");
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_st, 0, sizeof s_st);
    snprintf(s_st.kind, sizeof s_st.kind, "%s", kind);
    s_st.total = total;
    s_st.step_deg = step_deg;
    s_st.dwell_s = dwell_s;
    s_st.rpm = rpm;
    s_st.settle_s = settle_s;
    s_st.running = true;
    s_st.done = false;
    s_st.rows = 0;
    s_st.rms_mag = s_st.max_mag = NAN;
    s_st.rms_true = s_st.max_true = NAN;
    snprintf(s_st.msg, sizeof s_st.msg, "starting...");
    s_stop = false;
    s_task_up = true;
    memset(s_rows, 0, sizeof s_rows);
    xSemaphoreGive(s_lock);

    if (xTaskCreatePinnedToCore(test_task, "jigtest", 8192, NULL, 4, NULL, 0) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.running = false;
        s_task_up = false;
        snprintf(s_st.msg, sizeof s_st.msg, "ERR task create failed");
        xSemaphoreGive(s_lock);
        if (msg) snprintf(msg, cap, "ERR task create failed");
        return ESP_ERR_NO_MEM;
    }
    if (msg) {
        snprintf(msg, cap, "OK test %s started: %d pts, step=%.1f deg, dwell=%.1fs, settle=%.2fs, rpm=%.1f",
                 kind, total, (double)step_deg, (double)dwell_s, (double)settle_s, (double)rpm);
    }
    return ESP_OK;
}

void jig_test_stop(void)
{
    s_stop = true;
    char m[128];
    (void)jig_motor_stop(m, sizeof m);
    ESP_LOGW(TAG, "test stop requested");
}

void jig_test_status_get(jig_test_status_t *out)
{
    if (!out) return;
    if (!s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_lock);
}

size_t jig_test_csv(char *buf, size_t cap)
{
    if (!buf || cap == 0) return 0;
    size_t o = 0;
    const char *hdr = "idx,target_deg,motor_pos_deg,motor_delta_deg,"
                      "mag_avg_deg,mag_delta_deg,mag_err_deg,"
                      "true_avg_deg,true_delta_deg,true_err_deg,"
                      "n_mag,n_true,valid,kind\n";
    const size_t hl = strlen(hdr);
    if (hl + 1 >= cap) return 0;
    memcpy(buf, hdr, hl);
    o = hl;
    if (!s_lock) return o;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const char kind[8] = "MAG";
    (void)kind;
    for (int i = 0; i < s_st.rows && i < JIG_TEST_MAX_ROWS; i++) {
        const test_row_t *r = &s_rows[i];
        if (o + 256 >= cap) break;
        char line[256];
        char ma[24] = "nan", md[24] = "nan", me[24] = "nan";
        char ta[24] = "nan", td[24] = "nan", te[24] = "nan";
        if (isfinite(r->mag_avg)) snprintf(ma, sizeof ma, "%.3f", (double)r->mag_avg);
        if (isfinite(r->mag_delta)) snprintf(md, sizeof md, "%.3f", (double)r->mag_delta);
        if (isfinite(r->mag_err)) snprintf(me, sizeof me, "%.3f", (double)r->mag_err);
        if (isfinite(r->true_avg)) snprintf(ta, sizeof ta, "%.3f", (double)r->true_avg);
        if (isfinite(r->true_delta)) snprintf(td, sizeof td, "%.3f", (double)r->true_delta);
        if (isfinite(r->true_err)) snprintf(te, sizeof te, "%.3f", (double)r->true_err);
        const int w = snprintf(line, sizeof line,
                               "%d,%.2f,%.3f,%.3f,%s,%s,%s,%s,%s,%s,%d,%d,%d,%s\n",
                               r->idx, (double)r->target_deg, (double)r->motor_pos,
                               (double)r->motor_delta, ma, md, me, ta, td, te,
                               r->n_mag, r->n_true, r->valid ? 1 : 0, s_st.kind);
        if (w > 0 && o + (size_t)w < cap) {
            memcpy(buf + o, line, (size_t)w);
            o += (size_t)w;
        }
    }
    xSemaphoreGive(s_lock);
    buf[o] = '\0';
    return o;
}
