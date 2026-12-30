/**
 * jig_log.c - ring buffer mirror of the esp_log stream (see jig_log.h).
 *
 * Record layout in the ring: [u32 seq][u32 len][text]. A linear buffer with
 * head-drop compaction, not a circular one: the log rate here is hundreds of
 * bytes per second, so a memmove on overflow is invisible, and "walk the
 * records from the front" keeps tail() trivially correct across the wrap that
 * a circular buffer would have to special-case.
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#include "jig_log.h"

static char     s_ring[64 * 1024];      /* used portion = s_len, from offset 0 */
static size_t   s_len;
static uint32_t s_seq;                  /* seq of the last stored line */
static uint32_t s_dropped;
static bool     s_on;
static size_t   s_cap = 16 * 1024;
static SemaphoreHandle_t s_lock;
static vprintf_like_t s_prev_vprintf;

static int hook_vprintf(const char *fmt, va_list args)
{
    /* Copy the args BEFORE the real vprintf runs: vprintf consumes the
     * va_list, and rendering with an exhausted one is exactly the stream of
     * garbage bytes the first /log showed on the bench. */
    char line[256];
    int m = 0;
    if (s_on) {
        va_list ap;
        va_copy(ap, args);
        m = vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
    }
    const int n = s_prev_vprintf ? s_prev_vprintf(fmt, args) : 0;
    if (s_on && m > 0) {
        jig_log_capture_write(line, (size_t)(m < (int)sizeof line ? m
                                                                 : (int)sizeof line - 1));
    }
    return n;
}

esp_err_t jig_log_capture_init(int ring_kb)
{
    if (s_on) {
        return ESP_OK;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    int kb = ring_kb;
    if (kb < 2) kb = 2;
    if (kb > (int)sizeof s_ring / 1024) kb = (int)sizeof s_ring / 1024;
    s_cap = (size_t)kb * 1024;
    s_len = 0;
    s_on = true;
    s_prev_vprintf = esp_log_set_vprintf(hook_vprintf);
    return ESP_OK;
}

void jig_log_capture_write(const char *line, size_t len)
{
    if (!s_on || !len) {
        return;
    }
    /* Strip ANSI colour escapes: the console wants them, the Web Logs panel
     * would only show '[0;32m' noise. */
    char clean[256];
    size_t cl = 0;
    for (size_t i = 0; i < len && cl < sizeof clean; i++) {
        if (line[i] == 0x1b) {
            while (i < len && line[i] && !isalpha((unsigned char)line[i])) {
                i++;
            }
            continue;                      /* drops the terminating letter too */
        }
        clean[cl++] = line[i];
    }
    line = clean;   /* vsnprintf may return >255: the copy above is capped */
    len = cl;
    if (!len) {
        return;
    }
    /* One record per line: vsnprintf can emit a multi-line fmt (rare, but the
     * tail consumer treats '\n' as a record separator). */
    const char *p = line;
    while (len) {
        const char *nl = memchr(p, '\n', len);
        size_t ll = nl ? (size_t)(nl - p) + 1 : len;
        const size_t need = 8 + ll;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_len + need > s_cap) {
            /* Drop oldest records until it fits (head-drop, keep newest). */
            size_t drop = 0;
            while (drop < s_len) {
                uint32_t l;
                memcpy(&l, s_ring + drop + 4, 4);
                drop += 8 + l;
                s_dropped++;
                if (s_len - drop + need <= s_cap) {
                    break;
                }
            }
            if (drop >= s_len) {
                s_len = 0;
            } else {
                memmove(s_ring, s_ring + drop, s_len - drop);
                s_len -= drop;
            }
            if (s_len + need > s_cap) {
                /* single line bigger than the whole ring: drop it */
                s_dropped++;
                xSemaphoreGive(s_lock);
                p += ll; len -= ll;
                continue;
            }
        }
        const uint32_t seq = ++s_seq;
        const uint32_t l32 = (uint32_t)ll;
        memcpy(s_ring + s_len, &seq, 4);
        memcpy(s_ring + s_len + 4, &l32, 4);
        memcpy(s_ring + s_len + 8, p, ll);
        s_len += need;
        xSemaphoreGive(s_lock);
        p += ll;
        len -= ll;
    }
}

uint32_t jig_log_seq(void)
{
    return s_seq;
}

uint32_t jig_log_dropped(void)
{
    return s_dropped;
}

void jig_log_capture_clear(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_len = 0;
    xSemaphoreGive(s_lock);
}

size_t jig_log_tail(uint32_t since, char *out, size_t cap, uint32_t *next)
{
    if (next) {
        *next = s_seq;
    }
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t used = 0, off = 0;
    while (off + 8 <= s_len) {
        uint32_t seq, l;
        memcpy(&seq, s_ring + off, 4);
        memcpy(&l, s_ring + off + 4, 4);
        if (off + 8 + l > s_len) {
            break;
        }
        if (seq > since) {
            if (used + l + 1 > cap) {
                break;              /* caller advances `since` next time */
            }
            memcpy(out + used, s_ring + off + 8, l);
            used += l;
        }
        off += 8 + l;
    }
    out[used] = '\0';
    xSemaphoreGive(s_lock);
    return used;
}
