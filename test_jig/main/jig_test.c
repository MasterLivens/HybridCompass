/**
 * jig_test.c — stepped heading sweep against the motor angle, with direct
 * calibrated magnetometer heading (magcalhd), IMU stability fields, and an
 * optional "wait until IMU is quiet" condition after each mechanical move.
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

/* The IMU gyro Z residual bias is ~0.45..0.65 deg/s on the bench; a 0.5 deg/s
 * threshold made every QUIET wait hit the 15 s timeout (report 2026-12-31 §7.3). */
#define QUIET_ROT_LIMIT_DPS  1.0f

typedef struct {
    int   idx;
    float target_deg;
    float motor_pos, motor_delta;
    float mag_avg, mag_delta, mag_err;
    float true_avg, true_delta, true_err;
    int   n_mag, n_true;
    float magcal_avg, magcal_delta, magcal_err;
    int   n_magcal;
    float magraw_avg, raw_err;
    float rot_avg, rot_std;
    float roll_avg, roll_std;
    float pitch_avg, pitch_std;
    float b_avg, b_std;
    float magx_avg, magy_avg, magz_avg;
    float gnss_qual, gnss_bl, gnss_acc;
    uint32_t quiet_ms;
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

/* Wait until the motor reports reached; no settle delay here (see wait_stable). */
static bool move_rel_wait(float deg, float rpm)
{
    char m[192];
    const esp_err_t e = jig_motor_move_rel(deg, rpm, (int)g_jcfg.move_acc, m, sizeof m);
    if (e != ESP_OK) {
        test_msg("move failed: %s", m);
        return false;
    }
    const int timeout_ms = move_timeout_ms(deg, rpm);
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
    return true;
}

/* Mechanical settle + optional IMU-quiet wait. Returns actual wait time in ms. */
static void wait_stable(float settle_s, float quiet_s, uint32_t *out_ms)
{
    const int64_t t_start = esp_timer_get_time();
    if (!isfinite(settle_s) || settle_s < 0.0f) settle_s = 0.0f;
    if (settle_s > 30.0f) settle_s = 30.0f;
    if (settle_s > 0.0f) {
        vTaskDelay(pdMS_TO_TICKS((int)(settle_s * 1000.0f)));
    }
    if (!isfinite(quiet_s) || quiet_s <= 0.0f) {
        if (out_ms) *out_ms = (uint32_t)((esp_timer_get_time() - t_start) / 1000LL);
        return;
    }
    if (quiet_s > 15.0f) quiet_s = 15.0f;

    jig_compass_state_t c0;
    jig_compass_status(&c0);
    const bool use_rot = c0.online && c0.has_rot && c0.has_roll && c0.has_pitch;
    int64_t last_ts = 0;
    int64_t stable_since = 0;
    bool prev_ok = false;
    float prev_roll = 0.0f, prev_pitch = 0.0f, prev_mag = NAN;
    const int64_t deadline = esp_timer_get_time() + 15000000LL; /* quiet wait cap */
    bool timed_out = true;

    while (esp_timer_get_time() < deadline && !s_stop) {
        jig_compass_state_t c;
        jig_compass_status(&c);
        if (c.online && c.ts_us && c.ts_us != last_ts) {
            last_ts = c.ts_us;
            bool ok = true;
            if (use_rot) {
                if (!c.has_rot || !c.has_roll || !c.has_pitch) {
                    ok = false;
                } else if (fabsf(c.rot_dps) >= QUIET_ROT_LIMIT_DPS) {
                    ok = false;
                }
                if (ok && prev_ok) {
                    if (fabsf(c.roll_deg - prev_roll) >= 0.05f) ok = false;
                    if (fabsf(c.pitch_deg - prev_pitch) >= 0.05f) ok = false;
                    /* magcalhd has ~1-2 deg sample-to-sample noise at rest on
                     * the bench (calibrated magnetometer), so the IMU quiet
                     * criterion uses gyro/roll/pitch when available; the
                     * magcalhd criterion below is only for the fallback path. */
                }
                if (c.has_roll) prev_roll = c.roll_deg;
                if (c.has_pitch) prev_pitch = c.pitch_deg;
                if (c.has_cal && isfinite(c.magcalhd)) prev_mag = c.magcalhd;
                prev_ok = true;
            } else {
                float cur = NAN;
                if (c.has_cal && isfinite(c.magcalhd)) cur = c.magcalhd;
                else if (c.has_mag && isfinite(c.hdg_mag)) cur = c.hdg_mag;
                if (!isfinite(cur)) {
                    ok = false;
                } else if (prev_ok && isfinite(prev_mag) &&
                           fabsf(wrap180f(cur - prev_mag)) >= 0.1f) {
                    ok = false;
                }
                if (isfinite(cur)) prev_mag = cur;
                prev_ok = isfinite(prev_mag);
            }
            if (ok) {
                if (stable_since == 0) stable_since = esp_timer_get_time();
                if (esp_timer_get_time() - stable_since >=
                    (int64_t)(quiet_s * 1000000.0f)) {
                    timed_out = false;
                    break;
                }
            } else {
                stable_since = 0;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (out_ms) *out_ms = (uint32_t)((esp_timer_get_time() - t_start) / 1000LL);
    if (timed_out && !s_stop) {
        ESP_LOGW(TAG, "QUIET wait timed out after %.1f s (use_rot=%d) - proceeding",
                 (double)quiet_s, (int)use_rot);
    }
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

typedef struct { double s, sq; int n; } lin_t;

static void lin_add(lin_t *l, float v)
{
    if (!isfinite(v)) return;
    l->s += (double)v;
    l->sq += (double)v * (double)v;
    l->n++;
}

static float lin_mean(const lin_t *l)
{
    return l->n ? (float)(l->s / l->n) : NAN;
}

static float lin_std(const lin_t *l)
{
    if (l->n <= 1) return l->n ? 0.0f : NAN;
    const double m = l->s / l->n;
    double v = l->sq / l->n - m * m;
    if (v < 0.0) v = 0.0;
    return (float)sqrt(v);
}

typedef struct {
    double s, c;
    int n;
} circ_t;

static void circ_add(circ_t *v, float deg)
{
    if (!isfinite(deg)) return;
    const double a = (double)deg * M_PI / 180.0;
    v->s += sin(a);
    v->c += cos(a);
    v->n++;
}

static float circ_mean(const circ_t *v)
{
    if (!v->n) return NAN;
    return wrap360f((float)(atan2(v->s, v->c) * 180.0 / M_PI));
}

typedef struct {
    float mag_avg, true_avg, magcal_avg, magraw_avg;
    int   n_mag, n_true, n_magcal, n_magraw;
    float rot_avg, rot_std, roll_avg, roll_std, pitch_avg, pitch_std;
    float b_avg, b_std;
    float magx_avg, magy_avg, magz_avg;
    float gnss_qual, gnss_bl, gnss_acc;
} sample_t;

static void sample_dwell(float dwell_s, bool need_mag, sample_t *out)
{
    memset(out, 0, sizeof *out);
    out->mag_avg = out->true_avg = out->magcal_avg = out->magraw_avg = NAN;
    out->rot_avg = out->rot_std = out->roll_avg = out->roll_std = NAN;
    out->pitch_avg = out->pitch_std = out->b_avg = out->b_std = NAN;
    out->magx_avg = out->magy_avg = out->magz_avg = NAN;
    out->gnss_qual = out->gnss_bl = out->gnss_acc = NAN;
    circ_t cmag = {0}, ctrue = {0}, ccal = {0}, craw = {0};
    lin_t lrot = {0}, lroll = {0}, lpitch = {0}, lb = {0};
    lin_t lmx = {0}, lmy = {0}, lmz = {0};
    lin_t lqual = {0}, lbl = {0}, lacc = {0};
    int64_t last_ts = 0;
    bool saw_cal = false;
    const int64_t start = esp_timer_get_time();
    const int64_t end = start + (int64_t)(dwell_s * 1000000.0f);
    const int64_t hard_end = end + 3000000LL;   /* retry window for lost polls */
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const int got = need_mag ? cmag.n : ctrue.n;
        int got_cal = cmag.n;   /* replaced below when calibrated is required */
        if (need_mag && saw_cal) got_cal = ccal.n;
        const bool enough = (got >= 3) && (!need_mag || !saw_cal || got_cal >= 3);
        if (s_stop) break;
        if (now >= end && (enough || now >= hard_end)) break;
        jig_compass_state_t c;
        jig_compass_status(&c);
        if (c.online && c.ts_us && c.ts_us != last_ts) {
            last_ts = c.ts_us;
            if (c.valid) {
                /* hdg_mag is GNSS-derived while src=GNSS; only sample it as a
                 * magnetic measurement when MAG is actually the source. */
                if (strcasecmp(c.src, "MAG") == 0 &&
                    c.has_mag && isfinite(c.hdg_mag)) {
                    circ_add(&cmag, c.hdg_mag);
                }
                /* GNSS heading only counts when actually fixed (TAR quality=4),
                 * never an EKF hold or magnetic fallback labelled GNSS. */
                if (strcasecmp(c.src, "GNSS") == 0 && c.fix &&
                    c.has_true && isfinite(c.hdg_true)) {
                    circ_add(&ctrue, c.hdg_true);
                }
            }
            if (c.has_cal && isfinite(c.magcalhd)) {
                saw_cal = true;
                circ_add(&ccal, c.magcalhd);
            }
            if (c.has_raw && isfinite(c.maghdg)) circ_add(&craw, c.maghdg);
            if (c.has_rot && isfinite(c.rot_dps)) lin_add(&lrot, c.rot_dps);
            if (c.has_roll && isfinite(c.roll_deg)) lin_add(&lroll, c.roll_deg);
            if (c.has_pitch && isfinite(c.pitch_deg)) lin_add(&lpitch, c.pitch_deg);
            if (c.has_b && isfinite(c.b_uT)) lin_add(&lb, c.b_uT);
            if (c.has_magvec) {
                if (isfinite(c.magx_uT)) lin_add(&lmx, c.magx_uT);
                if (isfinite(c.magy_uT)) lin_add(&lmy, c.magy_uT);
                if (isfinite(c.magz_uT)) lin_add(&lmz, c.magz_uT);
            }
            if (c.has_qual) lin_add(&lqual, (float)c.qual);
            if (c.has_bl && isfinite(c.bl_m)) lin_add(&lbl, c.bl_m);
            if (c.has_acc && isfinite(c.acc_deg)) lin_add(&lacc, c.acc_deg);
        }
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    out->mag_avg = circ_mean(&cmag);
    out->true_avg = circ_mean(&ctrue);
    out->magcal_avg = circ_mean(&ccal);
    out->magraw_avg = circ_mean(&craw);
    out->n_mag = cmag.n;
    out->n_true = ctrue.n;
    out->n_magcal = ccal.n;
    out->n_magraw = craw.n;
    out->rot_avg = lin_mean(&lrot); out->rot_std = lin_std(&lrot);
    out->roll_avg = lin_mean(&lroll); out->roll_std = lin_std(&lroll);
    out->pitch_avg = lin_mean(&lpitch); out->pitch_std = lin_std(&lpitch);
    out->b_avg = lin_mean(&lb); out->b_std = lin_std(&lb);
    out->magx_avg = lin_mean(&lmx);
    out->magy_avg = lin_mean(&lmy);
    out->magz_avg = lin_mean(&lmz);
    out->gnss_qual = lin_mean(&lqual);
    out->gnss_bl = lin_mean(&lbl);
    out->gnss_acc = lin_mean(&lacc);
}

static void fmt_f(char *dst, size_t cap, float v)
{
    if (isfinite(v)) snprintf(dst, cap, "%.3f", (double)v);
    else snprintf(dst, cap, "nan");
}

static void run_test(const char *kind, float step, float dwell_s, float rpm,
                     float settle_s, float quiet_s)
{
    const int total = (int)(360.0f / step + 0.5f);
    const bool use_mag = (strcasecmp(kind, "MAG") == 0);
    float ref_motor = NAN, ref_mag = NAN, ref_true = NAN;
    float ref_magcal = NAN, ref_raw = NAN;
    double sum_m2 = 0, sum_t2 = 0, sum_mc2 = 0;
    float max_m = 0, max_t = 0, max_mc = 0;
    int cnt_m = 0, cnt_t = 0, cnt_mc = 0;
    bool ok = true;

    test_progress(0, total, "start %s sweep step=%.1f dwell=%.1fs settle=%.2fs quiet=%.2fs rpm=%.1f",
                  kind, (double)step, (double)dwell_s, (double)settle_s,
                  (double)quiet_s, (double)rpm);

    for (int i = 0; i < total && ok; i++) {
        if (s_stop) { ok = false; break; }
        if (i > 0) {
            test_progress(i, total, "move +%.1f deg -> index %d/%d", (double)step, i + 1, total);
            if (!move_rel_wait(step, rpm)) {
                ok = false;
                break;
            }
        }
        uint32_t qms = 0;
        test_progress(i, total, "settle/quiet %d/%d", i + 1, total);
        wait_stable(settle_s, quiet_s, &qms);
        if (s_stop) { ok = false; break; }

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
        row.magcal_avg = smp.magcal_avg;
        row.magraw_avg = smp.magraw_avg;
        row.true_avg = smp.true_avg;
        row.n_mag = smp.n_mag;
        row.n_magcal = smp.n_magcal;
        row.n_true = smp.n_true;
        row.rot_avg = smp.rot_avg; row.rot_std = smp.rot_std;
        row.roll_avg = smp.roll_avg; row.roll_std = smp.roll_std;
        row.pitch_avg = smp.pitch_avg; row.pitch_std = smp.pitch_std;
        row.b_avg = smp.b_avg; row.b_std = smp.b_std;
        row.magx_avg = smp.magx_avg;
        row.magy_avg = smp.magy_avg;
        row.magz_avg = smp.magz_avg;
        row.gnss_qual = smp.gnss_qual;
        row.gnss_bl = smp.gnss_bl;
        row.gnss_acc = smp.gnss_acc;
        row.quiet_ms = qms;

        if (i == 0) {
            ref_motor = pos;
            if (isfinite(smp.mag_avg)) ref_mag = smp.mag_avg;
            if (isfinite(smp.true_avg)) ref_true = smp.true_avg;
            if (isfinite(smp.magcal_avg)) ref_magcal = smp.magcal_avg;
            if (isfinite(smp.magraw_avg)) ref_raw = smp.magraw_avg;
            row.motor_delta = 0.0f;
            row.mag_delta = isfinite(ref_mag) ? 0.0f : NAN;
            row.true_delta = isfinite(ref_true) ? 0.0f : NAN;
            row.magcal_delta = isfinite(ref_magcal) ? 0.0f : NAN;
            row.mag_err = row.mag_delta;
            row.true_err = row.true_delta;
            row.magcal_err = row.magcal_delta;
            row.raw_err = 0.0f;
            row.valid = use_mag ? (smp.n_mag > 0) : (smp.n_true > 0);
        } else {
            row.motor_delta = wrap180f(pos - ref_motor);
            row.mag_delta = (isfinite(smp.mag_avg) && isfinite(ref_mag))
                            ? wrap180f(smp.mag_avg - ref_mag) : NAN;
            row.true_delta = (isfinite(smp.true_avg) && isfinite(ref_true))
                             ? wrap180f(smp.true_avg - ref_true) : NAN;
            row.magcal_delta = (isfinite(smp.magcal_avg) && isfinite(ref_magcal))
                               ? wrap180f(smp.magcal_avg - ref_magcal) : NAN;
            row.mag_err = isfinite(row.mag_delta)
                          ? wrap180f(row.mag_delta - row.motor_delta) : NAN;
            row.true_err = isfinite(row.true_delta)
                           ? wrap180f(row.true_delta - row.motor_delta) : NAN;
            row.magcal_err = isfinite(row.magcal_delta)
                             ? wrap180f(row.magcal_delta - row.motor_delta) : NAN;
            if (isfinite(smp.magraw_avg) && isfinite(ref_raw)) {
                const float rd = wrap180f(smp.magraw_avg - ref_raw);
                row.raw_err = wrap180f(rd - row.motor_delta);
            } else {
                row.raw_err = NAN;
            }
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
        if (isfinite(row.magcal_err)) {
            sum_mc2 += (double)row.magcal_err * row.magcal_err;
            if (fabsf(row.magcal_err) > max_mc) max_mc = fabsf(row.magcal_err);
            cnt_mc++;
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
        if (!move_rel_wait(back, rpm)) {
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
    if (cnt_mc) {
        s_st.rms_magcal = (float)sqrt(sum_mc2 / cnt_mc);
        s_st.max_magcal = max_mc;
        s_st.have_magcal_stats = true;
    }
    if (ok && !s_stop) {
        char extra[96] = "";
        if (cnt_mc) {
            snprintf(extra, sizeof extra, " | MAGCAL RMS=%.2f max=%.2f",
                     (double)s_st.rms_magcal, (double)s_st.max_magcal);
        }
        if (use_mag) {
            snprintf(s_st.msg, sizeof s_st.msg, "DONE %s: %d pts, MAG RMS=%.2f deg, max=%.2f deg%s",
                     kind, cnt_m, (double)s_st.rms_mag, (double)s_st.max_mag, extra);
        } else {
            snprintf(s_st.msg, sizeof s_st.msg, "DONE %s: %d pts, TRUE RMS=%.2f deg, max=%.2f deg%s",
                     kind, cnt_t, (double)s_st.rms_true, (double)s_st.max_true, extra);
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
    float step, dwell, rpm, settle, quiet;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(kind, sizeof kind, "%s", s_st.kind);
    step = s_st.step_deg;
    dwell = s_st.dwell_s;
    rpm = s_st.rpm;
    settle = s_st.settle_s;
    quiet = s_st.quiet_s;
    xSemaphoreGive(s_lock);

    run_test(kind, step, dwell, rpm, settle, quiet);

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
                         float rpm, float settle_s, float quiet_s,
                         char *msg, size_t cap)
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
    if (quiet_s < 0.0f || quiet_s > 15.0f || !isfinite(quiet_s)) {
        if (msg) snprintf(msg, cap, "ERR QUIET 0..15 s");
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
    if (strcasecmp(kind, "MAG") == 0) {
        if (!c.valid || !c.has_mag || strcasecmp(c.src, "MAG") != 0) {
            if (msg) snprintf(msg, cap,
                              "ERR TEST MAG requires src=MAG (valid=%d src=%s; "
                              "wait until GNSS fixed is off or use TEST GNSS/INTEG)",
                              c.valid, c.src);
            return ESP_ERR_INVALID_STATE;
        }
    } else {
        if (!c.valid || !c.has_true || strcasecmp(c.src, "GNSS") != 0 || !c.fix) {
            if (msg) snprintf(msg, cap,
                              "ERR compass GNSS heading not fixed (valid=%d src=%s "
                              "fix=%d qual=%d) - wait for $PQTMTAR qual=4",
                              c.valid, c.src, c.fix ? 1 : 0,
                              c.has_qual ? c.qual : -1);
            return ESP_ERR_INVALID_STATE;
        }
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
    s_st.quiet_s = quiet_s;
    s_st.running = true;
    s_st.done = false;
    s_st.rows = 0;
    s_st.rms_mag = s_st.max_mag = NAN;
    s_st.rms_true = s_st.max_true = NAN;
    s_st.rms_magcal = s_st.max_magcal = NAN;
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
        snprintf(msg, cap, "OK test %s started: %d pts, step=%.1f deg, dwell=%.1fs, settle=%.2fs, quiet=%.2fs, rpm=%.1f",
                 kind, total, (double)step_deg, (double)dwell_s,
                 (double)settle_s, (double)quiet_s, (double)rpm);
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
    const char *hdr =
        "idx,target_deg,motor_pos_deg,motor_delta_deg,"
        "mag_avg_deg,mag_delta_deg,mag_err_deg,"
        "true_avg_deg,true_delta_deg,true_err_deg,"
        "n_mag,n_true,valid,kind,"
        "magcal_avg_deg,magcal_delta_deg,magcal_err_deg,n_magcal,"
        "magraw_avg_deg,raw_err_deg,"
        "rot_avg_dps,rot_std_dps,roll_avg_deg,roll_std_deg,"
        "pitch_avg_deg,pitch_std_deg,b_avg_uT,b_std_uT,quiet_ms,"
        "gnss_qual,gnss_bl_m,gnss_acc_deg,"
        "magx_uT,magy_uT,magz_uT\n";
    const size_t hl = strlen(hdr);
    if (hl + 1 >= cap) return 0;
    memcpy(buf, hdr, hl);
    o = hl;
    if (!s_lock) {
        buf[o] = '\0';
        return o;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_st.rows && i < JIG_TEST_MAX_ROWS; i++) {
        const test_row_t *r = &s_rows[i];
        if (o + 512 >= cap) break;
        char ma[24], md[24], me[24], ta[24], td[24], te[24];
        char ca[24], cd[24], ce[24], ra[24], re[24];
        char rta[24], rts[24], rla[24], rls[24], pia[24], pis[24], ba[24], bs[24];
        char gq[24], gbl[24], gacc[24];
        char mx[24], my[24], mz[24];
        fmt_f(ma, sizeof ma, r->mag_avg);
        fmt_f(md, sizeof md, r->mag_delta);
        fmt_f(me, sizeof me, r->mag_err);
        fmt_f(ta, sizeof ta, r->true_avg);
        fmt_f(td, sizeof td, r->true_delta);
        fmt_f(te, sizeof te, r->true_err);
        fmt_f(ca, sizeof ca, r->magcal_avg);
        fmt_f(cd, sizeof cd, r->magcal_delta);
        fmt_f(ce, sizeof ce, r->magcal_err);
        fmt_f(ra, sizeof ra, r->magraw_avg);
        fmt_f(re, sizeof re, r->raw_err);
        fmt_f(rta, sizeof rta, r->rot_avg); fmt_f(rts, sizeof rts, r->rot_std);
        fmt_f(rla, sizeof rla, r->roll_avg); fmt_f(rls, sizeof rls, r->roll_std);
        fmt_f(pia, sizeof pia, r->pitch_avg); fmt_f(pis, sizeof pis, r->pitch_std);
        fmt_f(ba, sizeof ba, r->b_avg); fmt_f(bs, sizeof bs, r->b_std);
        fmt_f(gq, sizeof gq, r->gnss_qual);
        fmt_f(gbl, sizeof gbl, r->gnss_bl);
        fmt_f(gacc, sizeof gacc, r->gnss_acc);
        fmt_f(mx, sizeof mx, r->magx_avg);
        fmt_f(my, sizeof my, r->magy_avg);
        fmt_f(mz, sizeof mz, r->magz_avg);
        char line[800];
        const int w = snprintf(line, sizeof line,
                               "%d,%.2f,%.3f,%.3f,%s,%s,%s,%s,%s,%s,%d,%d,%d,%s,"
                               "%s,%s,%s,%d,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%lu,"
                               "%s,%s,%s,%s,%s,%s\n",
                               r->idx, (double)r->target_deg, (double)r->motor_pos,
                               (double)r->motor_delta,
                               ma, md, me, ta, td, te,
                               r->n_mag, r->n_true, r->valid ? 1 : 0, s_st.kind,
                               ca, cd, ce, r->n_magcal,
                               ra, re, rta, rts, rla, rls, pia, pis, ba, bs,
                               (unsigned long)r->quiet_ms,
                               gq, gbl, gacc, mx, my, mz);
        if (w > 0 && o + (size_t)w < cap) {
            memcpy(buf + o, line, (size_t)w);
            o += (size_t)w;
        }
    }
    xSemaphoreGive(s_lock);
    buf[o] = '\0';
    return o;
}
