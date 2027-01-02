/**
 * lc29h_rx.c — Quectel LC29H(EA) Moving-Base / Rover UART collector.
 *
 * Hardware topology: Base and Rover RTCM link is hardwired between the two
 * LC29H(EA) modules. ESP32-S3 reads NMEA/PQTM sentences ($PQTMTAR, $xxHDT,
 * $xxGGA, $xxRMC, $xxGSV, $PQTMVERNO) from GNSS1 and/or GNSS2 at
 * CONFIG_HC_GNSS_BAUD (default 460800 bps) without forwarding RTCM.
 *
 * Whichever UART (GNSS1=0 or GNSS2=1) receives $PQTMTAR or $xxHDT supplies the
 * external heading to hc_solver_ext_heading(), so bench wiring works regardless
 * of which port the Rover is plugged into.
 */
#include "sdkconfig.h"

#if CONFIG_HC_GNSS_BACKEND_LC29HEA

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"

#include "gnss_rx.h"
#include "hc_board.h"
#include "hc_capture.h"
#include "hc_cmd.h"
#include "hc_pps.h"
#include "hc_types.h"
#include "lc29h_proto.h"
#include "lc29h_rx.h"

static const char *TAG = "lc29h";

hc_gnss_t g_gnss[2];

typedef struct {
    hc_ext_heading_t tar;
    hc_ext_heading_t hdt;
    uint32_t         n_tar;
    uint32_t         n_tar_fix;
    uint32_t         n_hdt;
    uint32_t         n_gga;
    uint32_t         n_rmc;
    uint32_t         n_gsv;
    char             verno[64];
} lc29h_ant_state_t;

static lc29h_ant_state_t s_lc[2];
static hc_pair_diag_t    s_pair_diag;
static bool              s_gnss_rst_ready;

static void gnss_rst_init(void)
{
#if CONFIG_HC_GNSS_RST_GPIO >= 0
    if (s_gnss_rst_ready) {
        return;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_GNSS_RST,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&io) == ESP_OK) {
        gpio_set_level((gpio_num_t)PIN_GNSS_RST, 1);   /* RESET_N idle high */
        s_gnss_rst_ready = true;
        ESP_LOGI(TAG, "GNSS RESET GPIO%d configured high (active-low pulse)", PIN_GNSS_RST);
    }
#endif
}

esp_err_t hc_gnss_hw_reset(void)
{
#if CONFIG_HC_GNSS_RST_GPIO >= 0
    gnss_rst_init();
    if (!s_gnss_rst_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGW(TAG, "GNSS hardware reset: GPIO%d low 300 ms -> high, wait 2000 ms",
             PIN_GNSS_RST);
    gpio_set_level((gpio_num_t)PIN_GNSS_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(300));
    gpio_set_level((gpio_num_t)PIN_GNSS_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(2000));
    /* Do not let a pre-reset $PQTMTAR remain "fresh" for the solver. */
    for (int a = 0; a < 2; a++) {
        if (!g_gnss[a].lock) {
            continue;
        }
        xSemaphoreTake(g_gnss[a].lock, portMAX_DELAY);
        memset(&s_lc[a].tar, 0, sizeof s_lc[a].tar);
        memset(&s_lc[a].hdt, 0, sizeof s_lc[a].hdt);
        xSemaphoreGive(g_gnss[a].lock);
    }
    return ESP_OK;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

/* ----------------------------------------------------------- NMEA dispatch */
static void lc29h_update_gsv(hc_gnss_t *g, const lc29h_gsv_t *gsv)
{
    xSemaphoreTake(g->lock, portMAX_DELAY);
    hc_epoch_t *ep = &g->ep;
    if (gsv->msg_num == 1u && gsv->n_sats > 0u) {
        /* Keep existing entries from other constellations, refresh matching keys
         * or prune stale ones when table nears capacity. */
        if (ep->ngeo > HC_MAX_SV - 8u) {
            ep->ngeo = 0;
        }
    }
    for (uint8_t i = 0; i < gsv->n_sats; i++) {
        const lc29h_gsv_sat_t *sv = &gsv->sat[i];
        int slot = -1;
        for (uint16_t k = 0; k < ep->ngeo; k++) {
            if (ep->geo[k].key == sv->key) {
                slot = (int)k;
                break;
            }
        }
        if (slot < 0) {
            if (ep->ngeo >= HC_MAX_SV) {
                continue;
            }
            slot = (int)(ep->ngeo++);
        }
        ep->geo[slot].key         = sv->key;
        ep->geo[slot].elev        = sv->elev;
        ep->geo[slot].azim        = sv->azim;
        ep->geo[slot].cno         = sv->cno;
        ep->geo[slot].pseudorange = 0.0;
        ep->geo[slot].doppler     = 0.0f;
    }
    ep->have_geo = (ep->ngeo > 0u);
    ep->have_raw = true; /* lets hc_gnss_snapshot() feed the Web UI satellite table */
    ep->stamp_us = esp_timer_get_time();
    xSemaphoreGive(g->lock);
}

static void lc29h_handle_sentence(hc_gnss_t *g, const char *sentence)
{
    if (!lc29h_nmea_verify(sentence)) {
        g->n_ckerr++;
        return;
    }
    g->n_nmea++;
    const int64_t now = esp_timer_get_time();
    lc29h_ant_state_t *st = &s_lc[g->ant];

    /* 1) $PQTMTAR — Quectel Time & Attitude Report (preferred heading source) */
    lc29h_tar_t tar;
    if (lc29h_parse_pqtmtar(sentence, &tar)) {
        st->n_tar++;
        g->n_raw++;
        g->last_raw_us = now;
        const bool is_fixed = tar.valid && (tar.quality == LC29H_TAR_QUAL_FIXED ||
                              (CONFIG_HC_LC29H_TAR_MIN_QUALITY < 4 &&
                               tar.quality >= (uint8_t)CONFIG_HC_LC29H_TAR_MIN_QUALITY));
        if (is_fixed) {
            st->n_tar_fix++;
        }
        xSemaphoreTake(g->lock, portMAX_DELAY);
        st->tar.valid           = tar.valid;
        st->tar.fixed           = is_fixed;
        st->tar.quality         = tar.quality;
        st->tar.used_sv         = tar.used_sv;
        st->tar.heading_deg     = tar.heading_deg;
        st->tar.pitch_deg       = tar.pitch_deg;
        st->tar.roll_deg        = tar.roll_deg;
        st->tar.baseline_m      = tar.baseline_m;
        st->tar.acc_heading_deg = tar.acc_heading_deg;
        st->tar.acc_pitch_deg   = tar.acc_pitch_deg;
        st->tar.stamp_us        = now;
        st->tar.from_tar        = true;
        g->ep.t_epoch           = (double)tar.utc_ms * 0.001;
        g->ep.stamp_us          = now;
        g->ep.have_raw          = true;
        xSemaphoreGive(g->lock);
        return;
    }

    /* 2) $xxHDT — standard True Heading fallback.
     * HDT carries NO quality field of its own. Marking it FIXED on sight would
     * satisfy SPEC §5.2 #1 ("carrier-phase fix") with a sentence that proves
     * nothing: a module still in Float can emit HDT, and the EKF hold gate
     * (s_ever_fixed) would then start free-running a gyro for 60 s behind a
     * confident-looking HDT on the wire. HDT is therefore trusted as a fix only
     * while a FRESH $PQTMTAR from this same antenna already proved quality=FIXED;
     * otherwise it still feeds the diagnostic angle but cannot open the gate. */
    lc29h_hdt_t hdt;
    if (lc29h_parse_hdt(sentence, &hdt)) {
        st->n_hdt++;
        g->last_raw_us = now;
        const bool tar_backs_it = st->tar.stamp_us != 0 &&
                                  st->tar.fixed &&
                                  (now - st->tar.stamp_us) < 2000000LL;
        xSemaphoreTake(g->lock, portMAX_DELAY);
        st->hdt.valid           = hdt.valid;
        st->hdt.fixed           = hdt.valid && tar_backs_it;
        st->hdt.quality         = (hdt.valid && tar_backs_it)
                                  ? LC29H_TAR_QUAL_FIXED : LC29H_TAR_QUAL_NONE;
        st->hdt.used_sv         = g->ep.n_sats_nmea;
        st->hdt.heading_deg     = hdt.heading_deg;
        st->hdt.pitch_deg       = NAN;
        st->hdt.roll_deg        = NAN;
        st->hdt.baseline_m      = NAN;
        st->hdt.acc_heading_deg = NAN;
        st->hdt.acc_pitch_deg   = NAN;
        st->hdt.stamp_us        = now;
        st->hdt.from_tar        = false;
        xSemaphoreGive(g->lock);
        return;
    }

    /* 3) $xxGGA — position + GGA pass-through */
    lc29h_gga_t gga;
    if (lc29h_parse_gga(sentence, &gga)) {
        st->n_gga++;
        xSemaphoreTake(g->lock, portMAX_DELAY);
        hc_epoch_t *ep = &g->ep;
        ep->fix_quality = gga.fix_quality;
        ep->n_sats_nmea = gga.n_sats;
        ep->hdop        = gga.hdop;
        ep->tow_utc_ms  = gga.pos.itow_ms;
        ep->nmea_valid  = 1;
        if (gga.valid) {
            ep->lat_deg  = gga.pos.lat_deg;
            ep->lon_deg  = gga.pos.lon_deg;
            ep->alt_m    = (double)gga.pos.hmsl_m;
            ep->lat_hemi = (gga.pos.lat_deg < 0.0) ? 'S' : 'N';
            ep->lon_hemi = (gga.pos.lon_deg < 0.0) ? 'W' : 'E';
            g->pos         = gga.pos;
            g->pos_last_us = now;
        }
        /* Store GGA body without leading '$' and trailing '*CS' for nav_out */
        const char *body = (*sentence == '$') ? (sentence + 1) : sentence;
        const char *star = strchr(body, '*');
        size_t blen = star ? (size_t)(star - body) : strlen(body);
        if (blen + 1u > sizeof g->gga) {
            blen = sizeof g->gga - 1u;
        }
        memcpy(g->gga, body, blen);
        g->gga[blen] = '\0';
        g->gga_valid = gga.valid;
        xSemaphoreGive(g->lock);
        return;
    }

    /* 4) $xxRMC */
    lc29h_rmc_t rmc;
    if (lc29h_parse_rmc(sentence, &rmc)) {
        st->n_rmc++;
        xSemaphoreTake(g->lock, portMAX_DELAY);
        g->ep.nmea_valid = 1;
        xSemaphoreGive(g->lock);
        return;
    }

    /* 5) $xxGSV — sky view for Web UI / telemetry */
    lc29h_gsv_t gsv;
    if (lc29h_parse_gsv(sentence, &gsv)) {
        st->n_gsv++;
        g->n_geo++;
        lc29h_update_gsv(g, &gsv);
        return;
    }

    /* 6) $PQTMVERNO — firmware version reply */
    char ver[64];
    if (lc29h_parse_verno(sentence, ver, sizeof ver)) {
        hc_copy_str(st->verno, sizeof st->verno, ver);
        ESP_LOGI(TAG, "ANT%d PQTMVERNO: %s", g->ant + 1, st->verno);
        return;
    }
}

static void lc29h_feed_byte(hc_gnss_t *g, uint8_t b)
{
    if (b == '$') {
        g->in_line = true;
        g->llen    = 0;
        g->line[g->llen++] = '$';
        return;
    }
    if (!g->in_line) {
        return;
    }
    if (b == '\r' || b == '\n') {
        g->in_line = false;
        if (g->llen >= 6u) {
            g->line[g->llen] = '\0';
            lc29h_handle_sentence(g, g->line);
        }
        return;
    }
    if (g->llen + 1u < HC_MAX_SENT_LEN) {
        g->line[g->llen++] = (char)b;
    } else {
        g->in_line = false;
    }
}

/* ---------------------------------------------------------------- UART task */
static void lc29h_rx_task(void *arg)
{
    hc_gnss_t *g = &g_gnss[(intptr_t)arg];
    uint8_t buf[512];

    for (;;) {
        const int n = uart_read_bytes(g->port, buf, sizeof buf, pdMS_TO_TICKS(200));
        if (n <= 0) {
            continue;
        }
        const int64_t now_us = esp_timer_get_time();
        g->n_bytes += (uint32_t)n;
        hc_capture_push(g->ant, buf, (size_t)n, now_us, hc_pps_status(g->ant));
        if (g->bus_t0 == 0) {
            g->bus_t0 = now_us;
            g->bus_n0 = g->n_bytes;
        } else if (now_us - g->bus_t0 >= 2000000LL) {
            const float dt = (float)(now_us - g->bus_t0) * 1e-6f;
            g->bus_kbps = (float)(g->n_bytes - g->bus_n0) / dt / 1000.0f;
            g->bus_pct  = (int)((double)g->bus_kbps * 1000.0 * 100.0
                                / ((double)CONFIG_HC_GNSS_BAUD / 10.0) + 0.5);
            g->bus_t0 = now_us;
            g->bus_n0 = g->n_bytes;
        }

        if (g->n_peek < sizeof g->peek) {
            const uint32_t room = (uint32_t)sizeof g->peek - g->n_peek;
            const uint32_t take = ((uint32_t)n < room) ? (uint32_t)n : room;
            memcpy(&g->peek[g->n_peek], buf, take);
            g->n_peek += take;
        }

        for (int i = 0; i < n; i++) {
            lc29h_feed_byte(g, buf[i]);
        }
    }
}

/* --------------------------------------------------------------- public API */
esp_err_t hc_lc29h_send_nmea(int ant, const char *body)
{
    if (ant < 0 || ant > 1 || !body || !*body) {
        return ESP_ERR_INVALID_ARG;
    }
    char frame[128];
    const size_t n = lc29h_build_nmea(body, frame, sizeof frame);
    if (n == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const int w = uart_write_bytes(g_gnss[ant].port, frame, n);
    return (w == (int)n) ? ESP_OK : ESP_FAIL;
}

bool hc_lc29h_version(int ant, char *out, size_t cap)
{
    if (ant < 0 || ant > 1 || !out || cap == 0 || !s_lc[ant].verno[0]) {
        return false;
    }
    hc_copy_str(out, cap, s_lc[ant].verno);
    return true;
}

bool hc_lc29h_heading(hc_ext_heading_t *out, int *out_ant, int max_age_ms)
{
    if (!out) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    const int64_t limit_us = (max_age_ms > 0) ? ((int64_t)max_age_ms * 1000LL) : 0;

    hc_ext_heading_t best;
    memset(&best, 0, sizeof best);
    int best_ant = -1;

    /* Prefer $PQTMTAR from either antenna; fall back to $xxHDT if no fresh TAR. */
    for (int pass = 0; pass < 2 && best_ant < 0; pass++) {
        for (int a = 0; a < 2; a++) {
            if (!g_gnss[a].lock) {
                continue;
            }
            hc_ext_heading_t cand;
            xSemaphoreTake(g_gnss[a].lock, portMAX_DELAY);
            cand = (pass == 0) ? s_lc[a].tar : s_lc[a].hdt;
            xSemaphoreGive(g_gnss[a].lock);

            if (cand.stamp_us == 0) {
                continue;
            }
            if (limit_us > 0 && (now - cand.stamp_us) > limit_us) {
                continue;
            }
            if (best_ant < 0 || cand.stamp_us > best.stamp_us) {
                best     = cand;
                best_ant = a;
            }
        }
    }

    if (best_ant < 0) {
        return false;
    }
    *out = best;
    if (out_ant) {
        *out_ant = best_ant;
    }
    return true;
}

esp_err_t hc_gnss_start(int ant)
{
    if (ant < 0 || ant > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ant == 0) {
        gnss_rst_init();          /* keep main module out of reset from boot */
    }
    hc_gnss_t *g = &g_gnss[ant];
    memset(g, 0, sizeof *g);
    memset(&s_lc[ant], 0, sizeof s_lc[ant]);
    g->ant     = ant;
    g->port    = (ant == 0) ? HC_GNSS1_UART : HC_GNSS2_UART;
    g->tx_pin  = (ant == 0) ? PIN_GNSS1_TX  : PIN_GNSS2_TX;
    g->rx_pin  = (ant == 0) ? PIN_GNSS1_RX  : PIN_GNSS2_RX;
    g->pps_pin = (ant == 0) ? PIN_GNSS1_PPS : PIN_GNSS2_PPS;

    g->lock = xSemaphoreCreateMutex();
    if (!g->lock) {
        return ESP_ERR_NO_MEM;
    }

    uart_config_t uc = {
        .baud_rate           = CONFIG_HC_GNSS_BAUD,
        .data_bits           = UART_DATA_8_BITS,
        .parity              = UART_PARITY_DISABLE,
        .stop_bits           = UART_STOP_BITS_1,
        .flow_ctrl           = UART_HW_FLOWCTRL_DISABLE,
        .source_clk          = UART_SCLK_DEFAULT,
        .rx_flow_ctrl_thresh = 0,
    };
    ESP_RETURN_ON_ERROR(uart_param_config(g->port, &uc), TAG, "uart_param");
    ESP_RETURN_ON_ERROR(uart_set_pin(g->port, g->tx_pin, g->rx_pin,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        TAG, "uart_pin");
    ESP_RETURN_ON_ERROR(uart_driver_install(g->port, CONFIG_HC_GNSS_RX_BUFSIZE, 512, 8,
                                            NULL, 0), TAG, "uart_install");
    uart_set_mode(g->port, UART_MODE_UART);

    char name[12];
    snprintf(name, sizeof name, "lc29h%d", ant + 1);
    if (xTaskCreatePinnedToCore(lc29h_rx_task, name, 6144, (void *)(intptr_t)ant, 22,
                                &g->task, HC_CORE_SOLVER) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "ANT%d LC29H(EA) UART%d up @ %d bps (TX=GPIO%d RX=GPIO%d)",
             ant + 1, (int)g->port, (int)CONFIG_HC_GNSS_BAUD, g->tx_pin, g->rx_pin);
#if CONFIG_HC_LC29H_AUTO_CONFIG
    hc_gnss_enable_stream(ant, true);
#else
    hc_gnss_query_version(ant);
#endif
    return ESP_OK;
}

esp_err_t hc_gnss_enable_stream(int ant, bool enable)
{
    if (ant < 0 || ant > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    g_gnss[ant].stream_enabled = enable;
    if (!enable) {
        return hc_lc29h_send_nmea(ant, "PQTMCFGMSGRATE,W,PQTMTAR,0,1");
    }
    size_t ncmd = 0;
    const char *const *cmds = lc29h_init_cmd_bodies(&ncmd);
    for (size_t i = 0; i < ncmd; i++) {
        hc_lc29h_send_nmea(ant, cmds[i]);
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    return ESP_OK;
}

esp_err_t hc_gnss_query_version(int ant)
{
    return hc_lc29h_send_nmea(ant, "PQTMVERNO");
}

bool hc_gnss_snapshot(int ant, hc_epoch_t *out)
{
    if (ant < 0 || ant > 1 || !out || !g_gnss[ant].lock) {
        return false;
    }
    hc_gnss_t *g = &g_gnss[ant];
    bool ok = false;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->ep.have_raw || g->ep.have_geo || g->ep.nmea_valid) {
        *out = g->ep;
        ok = true;
    }
    xSemaphoreGive(g->lock);
    return ok;
}

bool hc_gnss_pair(hc_epoch_t *e1, hc_epoch_t *e2, double *dt_epoch, int age_tol_ms)
{
    /* Not used in LC29H(EA) mode: Base/Rover RTK pairing happens inside the
     * LC29H(EA) hardware over its direct RTCM link. */
    (void)e1; (void)e2; (void)dt_epoch; (void)age_tol_ms;
    return false;
}

void hc_gnss_pair_diag(hc_pair_diag_t *out)
{
    if (!out) {
        return;
    }
    hc_ext_heading_t h;
    int ant = -1;
    const bool have = hc_lc29h_heading(&h, &ant, 5000);
    memset(&s_pair_diag, 0, sizeof s_pair_diag);
    s_pair_diag.n_ok   = s_lc[0].n_tar + s_lc[1].n_tar + s_lc[0].n_hdt + s_lc[1].n_hdt;
    s_pair_diag.n_fail = g_gnss[0].n_ckerr + g_gnss[1].n_ckerr;
    if (have) {
        s_pair_diag.why = h.fixed
            ? (h.from_tar ? "LC29H(EA) $PQTMTAR RTK-FIXED" : "LC29H(EA) $xxHDT valid")
            : "LC29H(EA) $PQTMTAR float/unfixed (waiting for quality=4)";
    } else {
        s_pair_diag.why = "LC29H(EA) waiting for $PQTMTAR / $xxHDT";
    }
    *out = s_pair_diag;
}

bool hc_gnss_last_gga(int ant, char *out, size_t outcap)
{
    if (ant < 0 || ant > 1 || !out || outcap == 0 || !g_gnss[ant].lock) {
        return false;
    }
    hc_gnss_t *g = &g_gnss[ant];
    bool ok = false;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->gga_valid && g->gga[0]) {
        hc_copy_str(out, outcap, g->gga);
        ok = true;
    }
    xSemaphoreGive(g->lock);
    return ok;
}

bool hc_gnss_position(int ant, hd_pos_t *out, int max_age_ms, int *age_ms)
{
    if (ant < 0 || ant > 1 || !out) {
        return false;
    }
    hc_gnss_t *g = &g_gnss[ant];
    const int64_t age = g->pos_last_us ? (esp_timer_get_time() - g->pos_last_us) : -1;
    if (age < 0 || (max_age_ms > 0 && age > (int64_t)max_age_ms * 1000LL)) {
        return false;
    }
    if (age_ms) {
        *age_ms = (int)(age / 1000);
    }
    *out = g->pos;
    return true;
}

bool hc_gnss_gga(int ant, char *out, size_t cap)
{
    if (hc_gnss_last_gga(ant, out, cap)) {
        return true;
    }
    hd_pos_t p;
    if (!hc_gnss_position(ant, &p, 2000, NULL)) {
        return false;
    }
    int nsv = 0;
    if (g_gnss[ant].lock) {
        xSemaphoreTake(g_gnss[ant].lock, portMAX_DELAY);
        nsv = (int)g_gnss[ant].ep.n_sats_nmea;
        xSemaphoreGive(g_gnss[ant].lock);
    }
    return hd_build_gga(&p, nsv, -1.0f, out, cap) > 0;
}

esp_err_t hc_gnss_send_raw(int ant, uint8_t cls, uint8_t id,
                           const uint8_t *pay, size_t pay_len)
{
    (void)ant; (void)cls; (void)id; (void)pay; (void)pay_len;
    return ESP_ERR_NOT_SUPPORTED;
}

void hc_gnss_ack_counters(int ant, uint32_t *ok, uint32_t *nak)
{
    (void)ant;
    if (ok)  { *ok  = 0; }
    if (nak) { *nak = 0; }
}

bool hc_gnss_wait_ack(int ant, uint32_t ok_before, uint32_t nak_before,
                      int timeout_ms, bool *nak, uint8_t *cls, uint8_t *id)
{
    (void)ant; (void)ok_before; (void)nak_before; (void)timeout_ms;
    (void)nak; (void)cls; (void)id;
    return false;
}

int hc_gnss_seen_ids(int ant, char *out, size_t cap)
{
    if (ant < 0 || ant > 1 || !out || cap == 0) {
        return 0;
    }
    const lc29h_ant_state_t *st = &s_lc[ant];
    const int n = snprintf(out, cap,
                           "TAR x%lu(fix=%lu) HDT x%lu GGA x%lu RMC x%lu GSV x%lu",
                           (unsigned long)st->n_tar, (unsigned long)st->n_tar_fix,
                           (unsigned long)st->n_hdt, (unsigned long)st->n_gga,
                           (unsigned long)st->n_rmc, (unsigned long)st->n_gsv);
    return (n > 0 && (size_t)n < cap) ? n : 0;
}

#endif /* CONFIG_HC_GNSS_BACKEND_LC29HEA */
