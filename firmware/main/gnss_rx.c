/**
 * gnss_rx.c — dual TAU1201 receiver collector.
 */
#include "sdkconfig.h"

#if CONFIG_HC_GNSS_BACKEND_RAW_SOLVER

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "gnss_rx.h"
#include "hc_board.h"
#include "hc_cmd.h"
#include "hc_capture.h" /* Codex 2026-12-05 */
#include "hc_pps.h"
#include "hc_timebase.h"
#include "hc_types.h"

static const char *TAG = "gnss";

hc_gnss_t g_gnss[2];

/* Bring-up aid: histogram of every framed message, recognised or not.  This is
 * what tells "the module is silent" apart from "it streams something else". */
#define HD_HIST_N 12
static struct {
    uint32_t ci;          /* (cls << 8) | id */
    uint32_t n;
    uint16_t max_len;
} s_hist[2][HD_HIST_N];

/* returns the histogram slot, so the caller can dump the first payloads of a
 * class/id it has never seen before (see gnss_handle_msg) */
static int hist_add(int ant, const hd_msg_t *m)
{
    const uint32_t ci = ((uint32_t)m->cls << 8) | m->id;
    for (int i = 0; i < HD_HIST_N; i++) {
        if (s_hist[ant][i].ci == ci) {
            s_hist[ant][i].n++;
            if (m->len > s_hist[ant][i].max_len) {
                s_hist[ant][i].max_len = m->len;
            }
            return i;
        }
        if (s_hist[ant][i].ci == 0) {
            s_hist[ant][i].ci = ci;
            s_hist[ant][i].n = 1;
            s_hist[ant][i].max_len = m->len;
            return i;
        }
    }
    return -1;
}

static void hist_report(int ant, char *out, size_t cap)
{
    size_t k = 0;
    out[0] = 0;
    for (int i = 0; i < HD_HIST_N; i++) {
        if (!s_hist[ant][i].ci) {
            continue;
        }
        const int w = snprintf(&out[k], cap - k, "%02X/%02X x%u(%uB) ",
                               (unsigned)(s_hist[ant][i].ci >> 8),
                               (unsigned)(s_hist[ant][i].ci & 0xFFu),
                               (unsigned)s_hist[ant][i].n,
                               (unsigned)s_hist[ant][i].max_len);
        if (w <= 0 || (size_t)w >= cap - k) {
            break;
        }
        k += (size_t)w;
    }
}



/* --------------------------------------------------------------- tiny NMEA io */
static double nmea_coord_to_deg(const char *v, char hemi)
{
    /* ddmm.mmmm / dddmm.mmmm */
    if (!v || !*v) {
        return 0.0;
    }
    const char *dot = strchr(v, '.');
    if (!dot || dot - v < 4) {
        return 0.0;
    }
    char degbuf[8];
    const int ndeg = (int)(dot - v) - 2;
    if (ndeg <= 0 || ndeg >= (int)sizeof(degbuf)) {
        return 0.0;
    }
    memcpy(degbuf, v, ndeg);
    degbuf[ndeg] = 0;
    const double deg = atof(degbuf);
    const double min = atof(v + ndeg);
    double out = deg + min / 60.0;
    if (hemi == 'S' || hemi == 'W') {
        out = -out;
    }
    return out;
}

static bool nmea_field(const char *line, int idx, char *out, size_t outcap)
{
    size_t len = strlen(line);
    size_t start = 0;
    size_t commas = 0;
    size_t i = 0;
    for (; i < len; i++) {
        if (line[i] == ',') {
            if ((int)commas == idx) {
                break;
            }
            start = i + 1;
            commas++;
        }
    }
    if ((int)commas < idx) {
        return false;
    }
    size_t end = start;
    while (end < len && line[end] != ',' && line[end] != '*' && line[end] != '\r' &&
           line[end] != '\n') {
        end++;
    }
    size_t n = end - start;
    if (n + 1 > outcap) {
        n = outcap - 1;
    }
    memcpy(out, line + start, n);
    out[n] = 0;
    return true;
}

/* GGA quality is the gate for "the module itself is locked", used only for
 * diagnostics — the *heading* fix flag comes from the baseline solver. */
static void gnss_nmea_sentence(hc_gnss_t *g, const char *line)
{
    char f[24];
    const char *id = line + 2;      /* skip the 2-char talker id (GP/GN/BD) */
    g->n_nmea++;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    hc_epoch_t *ep = &g->ep;

    if (strncmp(id, "GGA", 3) == 0) {
        if (nmea_field(line, 1, f, sizeof f)) {
            const double tod = atof(f);
            ep->tow_utc_ms = (uint32_t)(tod * 1000.0);
        }
        if (nmea_field(line, 2, f, sizeof f)) {
            char hemi[4];
            nmea_field(line, 3, hemi, sizeof hemi);
            ep->lat_deg = nmea_coord_to_deg(f, hemi[0]);
            ep->lat_hemi = hemi[0];
        }
        if (nmea_field(line, 4, f, sizeof f)) {
            char hemi[4];
            nmea_field(line, 5, hemi, sizeof hemi);
            ep->lon_deg = nmea_coord_to_deg(f, hemi[0]);
            ep->lon_hemi = hemi[0];
        }
        if (nmea_field(line, 6, f, sizeof f)) {
            ep->fix_quality = (uint8_t)atoi(f);
        }
        if (nmea_field(line, 7, f, sizeof f)) {
            ep->n_sats_nmea = (uint8_t)atoi(f);
        }
        if (nmea_field(line, 8, f, sizeof f)) {
            ep->hdop = (float)atof(f);
        }
        if (nmea_field(line, 9, f, sizeof f)) {
            ep->alt_m = atof(f);
        }
        ep->nmea_valid = 1;
        /* 'line' points into g->line (same translation unit object), so a
         * restrict-qualified copy (snprintf/memcpy) is diagnosed by GCC; do a
         * plain bounded byte copy. */
        size_t i = 0;
        for (; i + 1 < sizeof g->gga && line[i]; i++) {
            g->gga[i] = line[i];
        }
        g->gga[i] = 0;
        g->gga_valid = true;
    } else if (strncmp(id, "RMC", 3) == 0) {
        ep->nmea_valid = 1;
    }
    xSemaphoreGive(g->lock);
}

static inline bool nmea_feed(hc_gnss_t *g, uint8_t b)
{
    if (b == '$') {
        g->in_line = true;
        g->llen = 0;
        if (g->line[0]) {
            g->line[0] = 0;
        }
        return false;
    }
    if (!g->in_line) {
        return false;
    }
    if (b == '\r' || b == '\n') {
        g->in_line = false;
        if (g->llen < 4 || g->line[0] != '$') {
            return false;
        }
        g->line[g->llen] = 0;
        /* verify checksum */
        const char *star = strchr(g->line, '*');
        if (!star) {
            return false;
        }
        uint8_t calc = 0;
        for (const char *p = g->line + 1; p < star; p++) {
            calc ^= (uint8_t)*p;
        }
        if ((int)strtol(star + 1, NULL, 16) != calc) {
            g->n_ckerr++;
            return false;
        }
        gnss_nmea_sentence(g, g->line + 1);   /* skip '$' */
        return true;
    }
    if (g->llen < HC_MAX_SENT_LEN - 1) {
        g->line[g->llen++] = (char)b;
    } else {
        g->in_line = false;
    }
    return false;
}

/* ------------------------------------------------------------ HD msg handler */
/* One hex dump per antenna per phase: the raw block layout of the shipped
 * firmware is not what SPEC §3.3 documents, and the bytes are the fastest way
 * to confirm a fitted header/stride. */
static void gnss_dump_rawx(hc_gnss_t *g, const hd_msg_t *m)
{
    static uint8_t ndumped[2];
    if (g->ant >= 2 || ndumped[g->ant] >= 1) {
        return;
    }
    ndumped[g->ant]++;
    ESP_LOGW(TAG, "ANT%d rawx len=%u: first 32 B and bytes at the fitted record start", g->ant,
             (unsigned)m->len);
    for (int base = 0; base < 2; base++) {
        const int off = base ? (int)m->len - 64 : 0;
        for (int row = 0; row < 2; row++) {
            char line[3 * 16 + 1];
            int k = 0;
            for (int i = 0; i < 16; i++) {
                const int idx = off + row * 16 + i;
                k += snprintf(&line[k], sizeof(line) - (size_t)k, "%02X ",
                              (idx < (int)m->len) ? m->pay[idx] : 0u);
            }
            ESP_LOGW(TAG, "  +%04d: %s", off + row * 16, line);
        }
    }
}

static void gnss_handle_msg(hc_gnss_t *g, const hd_msg_t *m)
{
    /* Which messages does this firmware actually stream? The ids only look like
     * u-blox's and the set varies per firmware build, so any new message is parsed
     * starting from these hex samples: the first three payloads of each class/id are
     * logged (three, because static and moving fields must be told apart without a
     * second receiver). Longer payloads are truncated. */
    const int hi = hist_add(g->ant, m);
    if (hi >= 0 && s_hist[g->ant][hi].n <= 3) {
        char hex[3 * 64 + 4];
        int w = 0;
        const int show = ((int)m->len < 64) ? (int)m->len : 64;
        for (int i = 0; i < show && w + 4 < (int)sizeof hex; i++) {
            w += snprintf(hex + w, sizeof hex - w, "%02X ", m->pay[i]);
        }
        hex[w] = '\0';
        ESP_LOGI(TAG, "ANT%d msg %02X %02X len=%u bytes: %s",
                 g->ant, m->cls, m->id, (unsigned)m->len, hex);
    }

    if (m->cls == HD_CLS_RXM && m->id == HD_ID_RXM_RAWX) {
        hd_rawx_rec_t recs[HC_MAX_CHAN];
        int n = 0;
        double t_epoch = 0, t_rx = 0;
        const uint16_t hdr = hd_rawx_header_len(m);
        if (!hd_parse_rawx(m, &t_epoch, &t_rx, recs, HC_MAX_CHAN, &n)) {
            g->n_ckerr++;
            return;
        }
        if (n == 0) {
            g->n_raw_empty++;
            if (hdr != g->rawx_hdr) {
                g->rawx_hdr = hdr;
                ESP_LOGI(TAG, "ANT%d rawx len=%u -> header %u B, 0 channels tracked (antenna/RF?)",
                         g->ant, (unsigned)m->len, (unsigned)hdr);
                gnss_dump_rawx(g, m);      /* one hex dump so the layout can be checked */
            }
            return;
        }
        if (hdr != g->rawx_hdr) {
            hd_rawx_layout_t lay;
            const bool fits = hd_rawx_fit(m, &lay);
            g->rawx_hdr = hdr;
            /* The header length breathes with the channel count, so this fires
             * about once per second.  Report the layout while it is still news
             * (first epochs, or a stride / fit change), not on every frame. */
            const bool stride_changed = (lay.stride != g->rawx_stride);
            g->rawx_stride = lay.stride;
            if (!fits || stride_changed || g->rawx_logged < 3u) {
                if (g->rawx_logged < 255u) {
                    g->rawx_logged++;
                }
                ESP_LOGI(TAG, "ANT%d rawx layout: header=%u B stride=%u B N=%d sane=%d/%d %s "
                              "| %d record(s), epoch %.3f s",
                         g->ant, (unsigned)lay.hdr, (unsigned)lay.stride, lay.n, lay.good, lay.n,
                         lay.spec ? "(SPEC 260+48N)" : "(AUTO-FIT, differs from SPEC)",
                         n, t_epoch);
            }
            if (!fits) {
                gnss_dump_rawx(g, m);   /* unknown wire format: show it once */
            }
        }
        g->n_raw++;
        g->last_raw_us = esp_timer_get_time();

        /* Tie this block to the receiver's own 1PPS edge - that is the pairing
         * key. A pulse captured after the block was read belongs to the NEXT
         * second, so the edge count goes back one and the time is unknown. */
        const hc_pps_stat_t *ps = hc_pps_status(g->ant);
        uint32_t pps_edges = 0;
        int64_t  pps_edge_us = 0;
        bool     pps_locked = false;
        if (ps) {
            pps_edges   = ps->n_edges;
            pps_edge_us = ps->last_edge_us;
            pps_locked  = ps->locked;
            if (pps_edge_us > g->last_raw_us) {
                pps_edges = (pps_edges > 0u) ? (pps_edges - 1u) : 0u;
                pps_edge_us = 0;
            }
        }
        const hc_tb_obs_t tb_in = {
            .have_raw    = true,
            .t_epoch     = t_epoch,
            .arrive_us   = g->last_raw_us,
            .pps_edges   = pps_edges,
            .pps_edge_us = pps_edge_us,
            .pps_locked  = pps_locked,
        };
        hc_tb_note_block(g->ant, &tb_in, NULL);   /* epoch base vs own pulse */

        xSemaphoreTake(g->lock, portMAX_DELAY);
        hc_epoch_t *ep = &g->ep;
        ep->pps_edges   = pps_edges;
        ep->pps_edge_us = pps_edge_us;
        ep->pps_locked  = pps_locked;
        ep->t_epoch = t_epoch;
        ep->t_rx    = t_rx;
        ep->stamp_us = g->last_raw_us;
        ep->nchan = (uint16_t)n;
        for (int i = 0; i < n; i++) {
            ep->chan[i].sv        = recs[i].sv;
            ep->chan[i].sig       = recs[i].sig;
            ep->chan[i].key       = hd_sv_key(recs[i].sv, recs[i].sig);
            ep->chan[i].carr_frac = recs[i].carr_frac;
            ep->chan[i].code_frac = recs[i].code_frac;
            ep->chan[i].nco_carr  = recs[i].nco_carr;
            ep->chan[i].lock      = recs[i].lock;
            ep->chan[i].snr       = recs[i].snr;
        }
        ep->have_raw = true;
        xSemaphoreGive(g->lock);

#if CONFIG_HC_LOG_SV_TABLE
        ESP_LOGI(TAG, "ANT%d epoch %.3f s  %d ch:", g->ant, t_epoch, n);
        for (int i = 0; i < n; i++) {
            ESP_LOGI(TAG, "  %-13s PRN %3u SNR %3u lock %3u  carr=%.6f  nco=%12.4f",
                     hd_sig_name(recs[i].sig), recs[i].sv, recs[i].snr, recs[i].lock,
                     (double)recs[i].carr_frac, recs[i].nco_carr);
        }
#endif
        return;
    }

    if (m->cls == HD_CLS_NAV && m->id == HD_ID_NAV_POSLLH) {
        /* The receiver's own position fix. Latitude and longitude come from here,
         * not from NMEA: this receiver firmware NAKs enabling NMEA output, while
         * it does stream its solution in binary - and the binary sentence does not
         * have to be re-parsed as text on the way in. */
        if (hd_parse_posllh(m->pay, m->len, &g->pos)) {
            g->pos_last_us = esp_timer_get_time();
        }
        return;
    }

    if (m->cls == HD_CLS_NAV && m->id == HD_ID_NAV_SVINFO) {
        hd_svinfo_rec_t recs[HC_MAX_SV];
        int n = 0;
        uint32_t itow = 0;
        if (!hd_parse_svinfo(m, &itow, recs, HC_MAX_SV, &n)) {
            g->n_ckerr++;
            return;
        }
        g->n_geo++;
        xSemaphoreTake(g->lock, portMAX_DELAY);
        hc_epoch_t *ep = &g->ep;
        ep->iTOW = itow;
        ep->ngeo = (uint16_t)n;
        for (int i = 0; i < n; i++) {
            /* SPEC §3.4: (elev, azim) give the ENU look vector without ephemeris */
            ep->geo[i].key        = recs[i].svid;
            ep->geo[i].cno        = recs[i].cno;
            ep->geo[i].elev       = recs[i].elev;
            ep->geo[i].azim       = recs[i].azim;
            ep->geo[i].pseudorange= recs[i].pseudorange;
            ep->geo[i].doppler    = recs[i].doppler;
        }
        ep->have_geo = true;
        xSemaphoreGive(g->lock);

#if CONFIG_HC_LOG_SV_TABLE
        /* The sky as the module sees it: elevation/azimuth are what the baseline
         * search turns into look vectors, so this table is the answer to "which
         * satellites, at which angles". ANT0 only - ANT1 sees the same sky. */
        if (g->ant == 0) {
            ESP_LOGI(TAG, "ANT0 sky table (0x01 0x30) iTOW=%u, %d sv:",
                     (unsigned)itow, n);
            for (int i = 0; i < n; i++) {
                ESP_LOGI(TAG, "  SV %3u  El %+3d deg  Az %6.1f deg  C/N0 %3u  "
                              "PR %9.1f km  PRR %8.2f m/s  flags %02X/%02X",
                         recs[i].svid, recs[i].elev, (double)recs[i].azim,
                         recs[i].cno, (double)(recs[i].pseudorange / 1000.0),
                         (double)recs[i].doppler, recs[i].health, recs[i].usable);
            }
        }
#endif
        return;
    }

    if (m->cls == 0x05) {                       /* ACK / NAK */
        g->ack_cls = m->len ? m->pay[0] : 0;
        g->ack_id  = m->len ? m->pay[1] : 0;
        if (m->id == 0x00) {
            g->ack_nak = 1;
            g->n_ack_nak++;
            ESP_LOGE(TAG, "ANT%d ACK-NAK for cls=%02X id=%02X (module rejected command)",
                     g->ant, g->ack_cls, g->ack_id);
        } else {
            g->ack_nak = 0;
            g->n_ack_ok++;
            ESP_LOGD(TAG, "ANT%d ACK-OK", g->ant);
        }
        return;
    }

    if (m->cls == HD_CLS_MON && m->id == HD_ID_MON_VER) {
        char ver[96] = {0};
        const int n = (m->len < (int)sizeof(ver) - 1) ? (int)m->len : (int)sizeof(ver) - 1;
        for (int i = 0; i < n; i++) {
            ver[i] = (m->pay[i] >= 0x20 && m->pay[i] < 0x7F) ? (char)m->pay[i] : ' ';
        }
        ESP_LOGI(TAG, "ANT%d MON-VER: %s", g->ant, ver);
        return;
    }
}

#if CONFIG_HC_CMD_ENABLE_UART
/* Commands addressed as '$CFG' + CR on the GNSS RX pin answer on the same port. It
 * exists because the bench often has only those two wires convenient; the
 * receiver itself ignores the reply lines (unknown NMEA verbs). */
void hc_gnss_cmd_tap(hc_gnss_t *g, uint8_t b)
{
    if (!g->cmd_active) {
        if (b != '$') {
            return;
        }
        g->cmd_active = true;
        g->cmd_n = 0;
        return;
    }
    if (b == '\r' || b == '\n') {
        g->cmd_active = false;
        g->cmd[g->cmd_n] = '\0';
        if (g->cmd_n == 0 || !hc_cmd_looks_like_command(g->cmd)) {
            return;                      /* the receiver's own NMEA, not for us */
        }
        char *rep = malloc(HC_CMD_REPLY_MAX);
        if (!rep) {
            return;
        }
        const int w = hc_cmd_exec(g->cmd, rep, HC_CMD_REPLY_MAX);
        uart_write_bytes(g->port, rep, (size_t)w);
        uart_flush(g->port);
        free(rep);
        ESP_LOGI(TAG, "ANT%d: command over the GNSS UART: %.48s", g->ant, g->cmd);
        return;
    }
    if (g->cmd_n + 1u < sizeof g->cmd) {
        g->cmd[g->cmd_n++] = (char)b;
    } else {
        g->cmd_active = false;           /* over-long line: drop it */
    }
}
#endif

/* ------------------------------------------------------------------ UART task */
static void gnss_rx_task(void *arg)
{
    hc_gnss_t *g = &g_gnss[(intptr_t)arg];
    uint8_t buf[512];
    int64_t last_cfg_try = 0;

    for (;;) {
        const int n = uart_read_bytes(g->port, buf, sizeof(buf), pdMS_TO_TICKS(200));
        if (n <= 0) {
            /* Receiver mute for >5 s: re-issue the enable frames (SPEC §3.2).
             * A TAU1201 that lost its config after a brown-out otherwise stays
             * silent forever and the compass would freeze on stale data. */
            const int64_t now = esp_timer_get_time();
            if (g->stream_enabled && g->last_raw_us == 0 &&
                now - last_cfg_try > 5000000) {
                last_cfg_try = now;
                char hex[sizeof(g->peek) * 3 + 1];
                const uint32_t np = g->n_peek;
                for (uint32_t i = 0; i < np; i++) {
                    sprintf(&hex[i * 3], "%02X ", g->peek[i]);
                }
                hex[np * 3] = 0;
                char hist[HD_HIST_N * 20 + 2];
                hist_report(g->ant, hist, sizeof hist);
                ESP_LOGW(TAG, "ANT%d: no usable raw epochs (rx=%u B, raw=%u empty=%u, ckerr=%u, "
                              "framed-too-big=%u, framed=%s)",
                         g->ant, (unsigned)g->n_bytes, (unsigned)g->n_raw,
                         (unsigned)g->n_raw_empty, (unsigned)g->n_ckerr,
                         (unsigned)(g->rx.n_lenerr + g->rx.n_over),
                         hist[0] ? hist : "nothing");
                ESP_LOGW(TAG, "ANT%d: wire head: %s", g->ant, np ? hex : "<silence>");
                g->n_peek = 0;                 /* show the live stream next time */
                hc_gnss_enable_stream(g->ant, true);
            }
            continue;
        }

        /* Codex 2026-12-05: retain bytes before any parsing/filtering. This
         * timestamp is UART read completion, not the GNSS sampling instant. */
        hc_capture_push(g->ant, buf, (size_t)n, esp_timer_get_time(),
                        hc_pps_status(g->ant));
        g->n_bytes += (uint32_t)n;
        {   /* UART load window (~2 s): what share of the line rate the receiver
             * stream actually eats. 32-bit readers, so no lock is needed. */
            const int64_t now_us = esp_timer_get_time();
            if (g->bus_t0 == 0) {
                g->bus_t0 = now_us;
                g->bus_n0 = g->n_bytes;
            } else if (now_us - g->bus_t0 >= 2000000LL) {
                const float dt = (float)(now_us - g->bus_t0) * 1e-6f;
                g->bus_kbps = (float)(g->n_bytes - g->bus_n0) / dt / 1000.0f;
                /* 8N1 = 10 bits on the wire per byte, so the line carries
                 * baud/10 bytes/s: 115200 bps is 11.5 kB/s, not 115 kB/s. */
                g->bus_pct  = (int)((double)g->bus_kbps * 1000.0 * 100.0
                                    / ((double)CONFIG_HC_GNSS_BAUD / 10.0) + 0.5);
                g->bus_t0 = now_us;
                g->bus_n0 = g->n_bytes;
            }
        }
        if (g->n_peek < sizeof g->peek) {
            const uint32_t room = (uint32_t)sizeof g->peek - g->n_peek;
            const uint32_t take = ((uint32_t)n < room) ? (uint32_t)n : room;
            for (uint32_t i = 0; i < take; i++) {
                g->peek[g->n_peek + i] = buf[i];
            }
            g->n_peek += take;
        }

        for (int i = 0; i < n; i++) {
            hd_msg_t msg;
            if (hd_rx_byte(&g->rx, buf[i], &msg)) {
                gnss_handle_msg(g, &msg);
            }
            nmea_feed(g, buf[i]);
#if CONFIG_HC_CMD_ENABLE_UART
            hc_gnss_cmd_tap(g, buf[i]);
#endif
        }
    }
}

/* ---------------------------------------------------------------- public API */
esp_err_t hc_gnss_start(int ant)
{
    if (ant < 0 || ant > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    hc_gnss_t *g = &g_gnss[ant];
    memset(g, 0, sizeof(*g));
    g->rawx_hdr = 0xFFFFu;        /* unknown yet */
    g->ant = ant;
    g->port = (ant == 0) ? HC_GNSS1_UART : HC_GNSS2_UART;
    g->tx_pin = (ant == 0) ? PIN_GNSS1_TX : PIN_GNSS2_TX;
    g->rx_pin = (ant == 0) ? PIN_GNSS1_RX : PIN_GNSS2_RX;
    g->pps_pin = (ant == 0) ? PIN_GNSS1_PPS : PIN_GNSS2_PPS;

    g->lock = xSemaphoreCreateMutex();
    if (!g->lock) {
        return ESP_ERR_NO_MEM;
    }

    g->paybuf = heap_caps_malloc(HD_MAX_PAYLOAD, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!g->paybuf) {
        g->paybuf = malloc(HD_MAX_PAYLOAD);   /* PSRAM fallback */
    }
    if (!g->paybuf) {
        return ESP_ERR_NO_MEM;
    }
    hd_rx_init(&g->rx, g->paybuf, HD_MAX_PAYLOAD);

    uart_config_t uc = {
        .baud_rate = CONFIG_HC_GNSS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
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
    snprintf(name, sizeof name, "gnss%d", ant + 1);
    const void *args = (const void *)(intptr_t)ant;
    if (xTaskCreatePinnedToCore(gnss_rx_task, name, 6144, (void *)args, 22,
                                &g->task, HC_CORE_SOLVER) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    hc_gnss_query_version(ant);
    hc_gnss_enable_stream(ant, CONFIG_HC_ENABLE_HD_STREAM);
    return ESP_OK;
}

esp_err_t hc_gnss_enable_stream(int ant, bool enable)
{
    hc_gnss_t *g = &g_gnss[ant];
    uint8_t frame[24];
    size_t n;

    /* 1) baseband raw carrier-phase stream: payload 01 = on, 00 = off */
    const uint8_t raw_on = enable ? 1 : 0;
    n = hd_build(frame, sizeof frame, HD_CLS_RXM, HD_ID_CFG_RAW, &raw_on, 1);
    if (n) {
        uart_write_bytes(g->port, (const char *)frame, n);
    }
    /* 2) NAV-SVINFO and NAV-POSLLH @1 Hz: payload = msgClass, msgId, on/off.
     *    POSLLH is the receiver's own position fix: latitude/longitude for the
     *    0183 port and the web page come from it, because this receiver firmware
     *    NAKs every attempt to switch NMEA output on (class 0x0E). */
    const uint8_t svpay[3] = { HD_CLS_NAV, HD_ID_NAV_SVINFO, enable ? 1 : 0 };
    n = hd_build(frame, sizeof frame, HD_CLS_CFG, HD_ID_CFG_MSG, svpay, 3);
    if (n) {
        uart_write_bytes(g->port, (const char *)frame, n);
    }
    const uint8_t pospay[3] = { HD_CLS_NAV, HD_ID_NAV_POSLLH, enable ? 1 : 0 };
    n = hd_build(frame, sizeof frame, HD_CLS_CFG, HD_ID_CFG_MSG, pospay, 3);
    if (n) {
        uart_write_bytes(g->port, (const char *)frame, n);
    }
    g->stream_enabled = enable;
    vTaskDelay(pdMS_TO_TICKS(20));
    return n ? ESP_OK : ESP_FAIL;
}

esp_err_t hc_gnss_hw_reset(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t hc_gnss_query_version(int ant)
{
    hc_gnss_t *g = &g_gnss[ant];
    uint8_t frame[16];
    const size_t n = hd_build(frame, sizeof frame, HD_CLS_MON, HD_ID_MON_VER, NULL, 0);
    if (!n) {
        return ESP_FAIL;
    }
    uart_write_bytes(g->port, (const char *)frame, n);
    return ESP_OK;
}

/* Bench probe of the module's configuration surface. Which messages a given HD8040D
 * firmware will switch on (a position/velocity solution, NMEA GGA, ...) is not in any
 * document we have, and the answer is per-firmware - so send a frame and read the
 * ACK-OK / ACK-NAK. 'HDSEND' in hc_cmd is the human-facing side of this. */
esp_err_t hc_gnss_send_raw(int ant, uint8_t cls, uint8_t id,
                           const uint8_t *pay, size_t pay_len)
{
    if (ant < 0 || ant > 1 || pay_len > 24) {
        return ESP_ERR_INVALID_ARG;
    }
    hc_gnss_t *g = &g_gnss[ant];
    uint8_t frame[40];
    const size_t n = hd_build(frame, sizeof frame, cls, id, pay, pay_len);
    if (!n) {
        return ESP_FAIL;
    }
    if ((size_t)uart_write_bytes(g->port, (const char *)frame, n) != n) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void hc_gnss_ack_counters(int ant, uint32_t *ok, uint32_t *nak)
{
    if (ant < 0 || ant > 1) {
        return;
    }
    if (ok) {
        *ok = g_gnss[ant].n_ack_ok;
    }
    if (nak) {
        *nak = g_gnss[ant].n_ack_nak;
    }
}

bool hc_gnss_wait_ack(int ant, uint32_t ok_before, uint32_t nak_before,
                      int timeout_ms, bool *nak, uint8_t *cls, uint8_t *id)
{
    if (ant < 0 || ant > 1) {
        return false;
    }
    hc_gnss_t *g = &g_gnss[ant];
    const int64_t t0 = esp_timer_get_time();
    while ((int64_t)(esp_timer_get_time() - t0) < (int64_t)timeout_ms * 1000) {
        if (g->n_ack_ok != ok_before || g->n_ack_nak != nak_before) {
            if (nak) {
                *nak = (g->ack_nak != 0);
            }
            if (cls) {
                *cls = g->ack_cls;
            }
            if (id) {
                *id = g->ack_id;
            }
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

int hc_gnss_seen_ids(int ant, char *out, size_t cap)
{
    if (ant < 0 || ant > 1 || !out || cap == 0) {
        return 0;
    }
    hist_report(ant, out, cap);       /* "01/30 x22(584B) 02/57 x22(2308B) ..." */
    return (int)strlen(out);
}

bool hc_gnss_snapshot(int ant, hc_epoch_t *out)
{
    hc_gnss_t *g = &g_gnss[ant];
    if (!g->lock) {
        return false;
    }
    bool ok = false;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->ep.have_raw) {
        *out = g->ep;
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
    if (age < 0 || (max_age_ms > 0 && age > (int64_t)max_age_ms * 1000)) {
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
    hd_pos_t p;
    if (!hc_gnss_position(ant, &p, 2000, NULL)) {
        return false;
    }
    /* Satellites in the fix: the pseudorange table of the last epoch, not the raw
     * channel count. */
    int nsv = 0;
    hc_gnss_t *g = &g_gnss[ant];
    if (g->lock) {
        xSemaphoreTake(g->lock, portMAX_DELAY);
        nsv = (int)g->ep.ngeo;
        xSemaphoreGive(g->lock);
    }
    /* HDOP is left empty rather than invented: 0x01 0x21 streams, but its payload
     * does not decode as u-blox DOP, so there is nothing verified to put there.
     * The module's own hAcc/vAcc are shown on the web page instead. */
    return hd_build_gga(&p, nsv, -1.0f, out, cap) > 0;
}

bool hc_gnss_last_gga(int ant, char *out, size_t outcap)
{
    hc_gnss_t *g = &g_gnss[ant];
    if (!g->lock || !g->gga_valid) {
        return false;
    }
    bool ok = false;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->gga_valid) {
        snprintf(out, outcap, "%s", g->gga);
        ok = true;
    }
    xSemaphoreGive(g->lock);
    return ok;
}

static hc_pair_diag_t s_pair;

void hc_gnss_pair_diag(hc_pair_diag_t *out)
{
    if (out) {
        *out = s_pair;
    }
}

bool hc_gnss_pair(hc_epoch_t *e1, hc_epoch_t *e2, double *dt_epoch, int age_tol_ms)
{
    const int64_t now = esp_timer_get_time();
    s_pair.why = "no snapshot";
    if (!hc_gnss_snapshot(0, e1) || !hc_gnss_snapshot(1, e2)) {
        /* Nothing to pair yet. Counted once rather than at the solver's 50 Hz: an
         * absent snapshot is one condition, not fifty refusals a second. */
        if (s_pair.n_ok + s_pair.n_fail == 0) {
            s_pair.n_fail++;
        }
        return false;
    }
    /* Count once per epoch, not once per solver iteration. task_solver runs at
     * 50 Hz and the receivers deliver at 1 Hz, so an ungated counter grows fifty
     * times faster than reality - 5455 "pairs" in 130 s of bench time, which made
     * the refused/paired ratio useless exactly where it mattered. Same stamp_us on
     * both sides means the same two blocks, so the answer is the same answer. */
    static int64_t s_seen1, s_seen2;
    const bool fresh = (e1->stamp_us != s_seen1) || (e2->stamp_us != s_seen2);
    if (fresh) {
        s_seen1 = e1->stamp_us;
        s_seen2 = e2->stamp_us;
    }
    s_pair.t1 = e1->t_epoch;      s_pair.t2 = e2->t_epoch;
    s_pair.age1_ms = (int)((now - e1->stamp_us) / 1000);
    s_pair.age2_ms = (int)((now - e2->stamp_us) / 1000);
    s_pair.n_chan1 = e1->nchan;    s_pair.n_chan2 = e2->nchan;
    s_pair.dt_s = e1->t_epoch - e2->t_epoch;

    if (!e1->have_raw || !e2->have_raw) {
        s_pair.why = e1->have_raw ? "ant2 has no rawx" : "ant1 has no rawx";
        if (fresh) {
            s_pair.n_fail++;
        }
        return false;
    }
    if ((now - e1->stamp_us) > (int64_t)age_tol_ms * 1000 ||
        (now - e2->stamp_us) > (int64_t)age_tol_ms * 1000) {
        s_pair.why = "stale epoch (SPEC 5.2 #2)";   /* never reuse stale observables */
        if (fresh) {
            s_pair.n_fail++;
        }
        return false;
    }
    /* The decision itself is pure and host-tested (hc_timebase.c): both blocks
     * must sit on the same locally captured 1PPS edge, and each receiver's rawx
     * epoch base must have been shown to follow its own pulse. */
    const hc_tb_obs_t o1 = {
        .have_raw = e1->have_raw, .t_epoch = e1->t_epoch, .arrive_us = e1->stamp_us,
        .pps_edges = e1->pps_edges, .pps_edge_us = e1->pps_edge_us,
        .pps_locked = e1->pps_locked,
    };
    const hc_tb_obs_t o2 = {
        .have_raw = e2->have_raw, .t_epoch = e2->t_epoch, .arrive_us = e2->stamp_us,
        .pps_edges = e2->pps_edges, .pps_edge_us = e2->pps_edge_us,
        .pps_locked = e2->pps_locked,
    };
    hc_tb_diag_t tb;
    const bool ok = hc_tb_pair(&o1, &o2, now, age_tol_ms, &tb);

    s_pair.used_pps   = tb.used_pps;
    s_pair.pps_edges1 = o1.pps_edges;
    s_pair.pps_edges2 = o2.pps_edges;
    s_pair.dt_pps_ms  = tb.dt_pps_ms;
    s_pair.edge_diff  = tb.edge_diff;
    s_pair.lock1      = tb.lock1;
    s_pair.lock2      = tb.lock2;
    s_pair.lock_ok1   = tb.lock_ok[0];
    s_pair.lock_bad1  = tb.lock_bad[0];
    s_pair.lock_ok2   = tb.lock_ok[1];
    s_pair.lock_bad2  = tb.lock_bad[1];
    s_pair.resid1_ms  = tb.resid1_ms;
    s_pair.resid2_ms  = tb.resid2_ms;
    s_pair.emit1_ms   = tb.emit1_ms;
    s_pair.emit2_ms   = tb.emit2_ms;
    s_pair.why        = tb.why;

    if (!ok) {
        if (fresh) {
            s_pair.n_fail++;
        }
        return false;
    }
    if (dt_epoch) {
        /* Report the pulse difference: it is the timing error that actually
         * enters the double difference, not the counter mismatch. */
        *dt_epoch = tb.used_pps ? tb.dt_pps_ms / 1000.0 : tb.dt_epoch_s;
    }
    if (fresh) {
        s_pair.n_ok++;
    }
    return true;
}

#endif /* CONFIG_HC_GNSS_BACKEND_RAW_SOLVER */
