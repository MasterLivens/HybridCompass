/* Codex 2026-12-05. Capture UART reads BEFORE protocol decoding, including
 * unknown/invalid frames. No printing or file IO in the receiver task.
 * READ drains a bounded ring over the USB command console. Overflow is counted,
 * never hidden. PPS fields are a diagnostic snapshot, NOT measurement times. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hc_capture.h"

#define CAP_CHUNK 512
#define CAP_SLOTS 32
#define CAP_LEASE_US 30000000LL
typedef struct {
    uint32_t seq, dropped, edges;
    int64_t rx_us, pps_us;
    uint16_t n;
    uint8_t ant, locked;
    uint8_t bytes[CAP_CHUNK];
} chunk_t;
static SemaphoreHandle_t s_lock;
static chunk_t *s_ring;
static unsigned s_head, s_count;
static uint32_t s_seq[2], s_drop[2];
static bool s_on;
static int64_t s_deadline;

esp_err_t hc_capture_init(void)
{
    /* Called once before starting receivers/command tasks. */
    if (!s_lock) { s_lock = xSemaphoreCreateMutex(); }
    return s_lock ? ESP_OK : ESP_ERR_NO_MEM;
}

void hc_capture_push(int ant, const uint8_t *data, size_t n, int64_t rx_us,
                     const hc_pps_stat_t *pps)
{
    if (!s_lock || ant < 0 || ant > 1 || !data || !n) { return; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (esp_timer_get_time() >= s_deadline) { s_on = false; }
    if (s_on) {
        const uint32_t seq = ++s_seq[ant];
        if (s_count == CAP_SLOTS || n > CAP_CHUNK) {
            s_drop[ant]++;
        } else {
            chunk_t *c = &s_ring[(s_head + s_count) % CAP_SLOTS];
            c->ant = (uint8_t)(ant + 1);
            c->seq = seq;
            c->dropped = s_drop[ant];
            c->rx_us = rx_us;
            c->pps_us = pps ? pps->last_edge_us : 0;
            c->edges = pps ? pps->n_edges : 0;
            c->locked = pps && pps->locked;
            c->n = (uint16_t)n;
            memcpy(c->bytes, data, n);
            s_count++;
        }
    }
    xSemaphoreGive(s_lock);
}

static int capture_command(const char *arg, char *out, size_t cap)
{
    if (!s_lock) { return snprintf(out, cap, "ERR RAWLOG not initialized\r\n"); }
    if (!arg) { arg = ""; }
    /* 1200 bytes accommodates the largest RAW1 line. Never consume an item
     * if this transport cannot carry its full record. */
    if (!strcasecmp(arg, "READ") && cap < 1200) {
        return snprintf(out, cap, "ERR RAWLOG reply buffer too small\r\n");
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (esp_timer_get_time() >= s_deadline) { s_on = false; }
    if (!strcasecmp(arg, "ON")) {
        if (!s_ring) { s_ring = calloc(CAP_SLOTS, sizeof *s_ring); }
        if (!s_ring) {
            xSemaphoreGive(s_lock);
            return snprintf(out, cap, "ERR RAWLOG no memory\r\n");
        }
        if (!s_on) {
            s_head = s_count = 0;
            memset(s_seq, 0, sizeof s_seq);
            memset(s_drop, 0, sizeof s_drop);
        }
        s_on = true;
        s_deadline = esp_timer_get_time() + CAP_LEASE_US;
    } else if (!strcasecmp(arg, "OFF")) {
        s_on = false; /* queued data remains available for final drain */
    } else if (!strcasecmp(arg, "READ")) {
        if (s_on) { s_deadline = esp_timer_get_time() + CAP_LEASE_US; }
        if (s_count) {
            chunk_t c = s_ring[s_head];
            s_head = (s_head + 1) % CAP_SLOTS;
            s_count--;
            xSemaphoreGive(s_lock);
            int w = snprintf(out, cap, "RAW1 %u %lu %lld %lld %lu %u %lu %u ",
                c.ant, (unsigned long)c.seq, (long long)c.rx_us, (long long)c.pps_us,
                (unsigned long)c.edges, c.locked, (unsigned long)c.dropped, c.n);
            static const char hex[] = "0123456789ABCDEF";
            for (unsigned i = 0; i < c.n; i++) {
                out[w++] = hex[c.bytes[i] >> 4];
                out[w++] = hex[c.bytes[i] & 15];
            }
            /* FNV-1a over ASCII from RAW1 through the last hex digit protects
             * BOTH timing metadata and UART bytes against console corruption. */
            uint32_t hash = 2166136261u;
            for (int i = 0; i < w; i++) { hash = (hash ^ (uint8_t)out[i]) * 16777619u; }
            w += snprintf(out + w, cap - (size_t)w, " %08lX\r\n", (unsigned long)hash);
            return w;
        }
        xSemaphoreGive(s_lock);
        return snprintf(out, cap, "RAWEMPTY\r\n");
    } else if (*arg && strcasecmp(arg, "STATUS")) {
        xSemaphoreGive(s_lock);
        return snprintf(out, cap, "ERR RAWLOG ON|OFF|READ|STATUS\r\n");
    }
    const int w = snprintf(out, cap,
        "RAWSTAT on=%u queued=%u a1_seq=%lu a1_drop=%lu a2_seq=%lu a2_drop=%lu\r\n",
        s_on, s_count, (unsigned long)s_seq[0], (unsigned long)s_drop[0],
        (unsigned long)s_seq[1], (unsigned long)s_drop[1]);
    xSemaphoreGive(s_lock);
    return w;
}

int hc_capture_command(const char *arg, char *out, size_t cap)
{
    if (!out || !cap) { return 0; }
    const int n = capture_command(arg, out, cap);
    return n < 0 ? 0 : ((size_t)n >= cap ? (int)(cap - 1) : n);
}
