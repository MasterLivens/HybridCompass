/**
 * hc_pps.c — dual 1PPS time-base capture.
 */
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"

#include "hc_board.h"
#include "hc_pps.h"

static const char *TAG = "pps";

#if CONFIG_HC_USE_MCPWM_CAPTURE
#include "driver/mcpwm_cap.h"
#include "driver/mcpwm_prelude.h"
#endif

#define PPS_HISTORY 32

typedef struct {
    hc_pps_stat_t st;
    int64_t hist[PPS_HISTORY];
    int hist_n, hist_idx;
} pps_ctx_t;

static pps_ctx_t s_pps[2];
static uint32_t s_res_hz = 80000000u;    /* updated from the driver at init */
static bool s_running;

#if CONFIG_HC_USE_MCPWM_CAPTURE
static mcpwm_cap_timer_handle_t s_cap_timer;
static mcpwm_cap_channel_handle_t s_cap_ch[2];
#endif

static void IRAM_ATTR pps_record(int ant, uint64_t raw, int64_t wall_us)
{
    pps_ctx_t *c = &s_pps[ant];
    hc_pps_stat_t *s = &c->st;

    if (s->n_edges) {
        const int64_t dt_ns = (int64_t)((wall_us - s->last_edge_us) * 1000LL);
        if (dt_ns > 800000000LL && dt_ns < 1200000000LL) {
            s->period_ns = dt_ns;
            c->hist[c->hist_idx] = dt_ns - 1000000000LL;
            c->hist_idx = (c->hist_idx + 1) % PPS_HISTORY;
            if (c->hist_n < PPS_HISTORY) {
                c->hist_n++;
            }
            int64_t sum = 0;
            for (int i = 0; i < c->hist_n; i++) {
                sum += c->hist[i];
            }
            const int64_t mean = sum / (int64_t)c->hist_n;
            /* mean absolute deviation instead of sqrt(): the ISR must stay
             * IRAM-safe (no FPU/libm calls) when CONFIG_MCPWM_ISR_IRAM_SAFE. */
            int64_t mad = 0;
            for (int i = 0; i < c->hist_n; i++) {
                int64_t dv = c->hist[i] - mean;
                if (dv < 0) {
                    dv = -dv;
                }
                mad += dv;
            }
            s->jitter_ns = (int32_t)(mad / (int64_t)c->hist_n);
            s->locked = (c->hist_n >= 8) && (s->jitter_ns < 2000000);
        }
    }
    s->last_cap_raw = raw;
    s->last_edge_us = wall_us;
    s->n_edges++;

    /* inter-receiver skew of the same second */
    const int other = ant ^ 1;
    if (s_pps[other].st.n_edges) {
        const int64_t d = wall_us - s_pps[other].st.last_edge_us;
        if (d > -2000000 && d < 2000000) {
            s->skew_ns = d * 1000LL;
        }
    }
}

#if CONFIG_HC_USE_MCPWM_CAPTURE
static bool IRAM_ATTR pps_cap_cb(mcpwm_cap_channel_handle_t ch,
                                 const mcpwm_capture_event_data_t *edata,
                                 void *user_ctx)
{
    (void)user_ctx;   /* IDF v6 requires an internal-RAM context pointer; the
                       * channel handle identifies the antenna instead. */
    const int ant = (ch == s_cap_ch[1]) ? 1 : 0;
    pps_record(ant, (uint64_t)edata->cap_value, esp_timer_get_time());
    return false;      /* no higher-priority task needs waking */
}
#else
static void IRAM_ATTR pps_gpio_isr(void *arg)
{
    const int ant = (int)(intptr_t)arg;
    pps_record(ant, 0, esp_timer_get_time());
}
#endif

esp_err_t hc_pps_init(void)
{
    memset(s_pps, 0, sizeof s_pps);
    const int pins[2] = { PIN_GNSS1_PPS, PIN_GNSS2_PPS };

#if CONFIG_HC_USE_MCPWM_CAPTURE
    mcpwm_capture_timer_config_t tc = {
        .group_id = 0,
        .clk_src = MCPWM_CAPTURE_CLK_SRC_DEFAULT,   /* APB -> 80 MHz on S3 */
        .resolution_hz = 0,                        /* driver picks APB     */
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_capture_timer(&tc, &s_cap_timer), TAG, "cap timer");

    for (int a = 0; a < 2; a++) {
        mcpwm_capture_channel_config_t cc = {
            .gpio_num = pins[a],
            .intr_priority = 0,
            .prescale = 1,
        };
        cc.flags.pos_edge = true;
        /* IDF v6 dropped pull_up/pull_down from the capture-channel flags; set the
         * pad bias explicitly instead (works on v5.x too). */
        gpio_set_pull_mode((gpio_num_t)pins[a], GPIO_PULLDOWN_ONLY);
        ESP_RETURN_ON_ERROR(mcpwm_new_capture_channel(s_cap_timer, &cc, &s_cap_ch[a]),
                            TAG, "cap chan %d", a);
        const mcpwm_capture_event_callbacks_t cbs = { .on_cap = pps_cap_cb };
        ESP_RETURN_ON_ERROR(mcpwm_capture_channel_register_event_callbacks(
                                s_cap_ch[a], &cbs, NULL),
                            TAG, "cap cbs %d", a);
        ESP_RETURN_ON_ERROR(mcpwm_capture_channel_enable(s_cap_ch[a]), TAG, "cap en %d", a);
    }
    ESP_RETURN_ON_ERROR(mcpwm_capture_timer_enable(s_cap_timer), TAG, "timer en");
    ESP_RETURN_ON_ERROR(mcpwm_capture_timer_start(s_cap_timer), TAG, "timer start");

    uint32_t res = 0;
    if (mcpwm_capture_timer_get_resolution(s_cap_timer, &res) == ESP_OK && res) {
        s_res_hz = res;
    }
    ESP_LOGI(TAG, "MCPWM capture armed: %lu Hz time base (%.1f ns), PPS on GPIO%d/GPIO%d",
             (unsigned long)s_res_hz, 1.0e9 / (double)s_res_hz, pins[0], pins[1]);
#else
    const gpio_config_t gc = {
        .pin_bit_mask = (1ULL << PIN_GNSS1_PPS) | (1ULL << PIN_GNSS2_PPS),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&gc), TAG, "pps pins");
    /* IRAM flag: the dispatcher and pps_gpio_isr must survive cache disables. */
    ESP_RETURN_ON_ERROR(gpio_install_isr_service(ESP_INTR_FLAG_IRAM), TAG, "gpio isr");
    for (int a = 0; a < 2; a++) {
        ESP_RETURN_ON_ERROR(gpio_isr_handler_add((gpio_num_t)pins[a], pps_gpio_isr,
                                                 (void *)(intptr_t)a),
                            TAG, "isr %d", a);
    }
    s_res_hz = 1000000u;    /* esp_timer resolution */
    ESP_LOGW(TAG, "1PPS on the shared GPIO ISR (1 us time base) — enable "
                  "CONFIG_HC_USE_MCPWM_CAPTURE for 12.5 ns resolution");
#endif

    s_running = true;
    return ESP_OK;
}

const hc_pps_stat_t *hc_pps_status(int ant)
{
    if (ant < 0 || ant > 1) {
        return &s_pps[0].st;
    }
    return &s_pps[ant].st;
}

bool hc_pps_both_locked(void)
{
    if (!s_running) {
        return false;
    }
    for (int a = 0; a < 2; a++) {
        const hc_pps_stat_t *s = &s_pps[a].st;
        if (!s->locked || (esp_timer_get_time() - s->last_edge_us) > 2000000) {
            return false;
        }
    }
    return true;
}
