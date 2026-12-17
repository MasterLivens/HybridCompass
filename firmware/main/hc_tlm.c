/**
 * hc_tlm.c — sentence construction for the UDP telemetry push.
 *
 * Format decisions that matter to whoever consumes this (PROTOCOL.md documents
 * the field order):
 *  - one sentence per line, CRLF, NMEA-style XOR checksum;
 *  - NAN is emitted as the literal "nan" so a suppressed heading can never be
 *    mistaken for a real one;
 *  - fields never move position within a sentence id; new fields are appended
 *    at the end and the digit after the talker stays the field-set version.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hc_tlm.h"

uint8_t hc_tlm_checksum(const char *body)
{
    uint8_t cs = 0;
    for (const char *p = body; *p; p++) {
        if (*p == '$') {
            continue;
        }
        if (*p == '*') {
            break;
        }
        cs ^= (uint8_t)*p;
    }
    return cs;
}

/* Appender with an explicit byte budget: a sentence that does not fit is
 * dropped whole rather than truncated into an invalid checksum. */
typedef struct {
    char  *p;
    size_t n;
    size_t cap;
} bld_t;

static int put(bld_t *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const size_t room = (b->cap > b->n) ? b->cap - b->n : 0;
    const int w = vsnprintf(b->p ? b->p + b->n : NULL, room, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= room) {
        return 0;
    }
    b->n += (size_t)w;
    return w;
}

static void put_f(bld_t *b, float v, int digits)
{
    if (isfinite(v)) {
        put(b, "%.*f", digits, (double)v);
    } else {
        put(b, "nan");
    }
}

/* Terminate one sentence: '*' + 2-hex checksum + CRLF, checksummed over the body
 * that was emitted since the '$'. Returns false when even the trailer did not
 * fit, in which case the caller rewinds. */
static bool finish(bld_t *b, size_t body_start)
{
    if (!b->p || body_start >= b->n) {
        return false;
    }
    const uint8_t cs = hc_tlm_checksum(b->p + body_start);
    char tail[8];
    const int w = snprintf(tail, sizeof tail, "*%02X\r\n", cs);
    if (w < 0 || b->n + (size_t)w >= b->cap) {
        return false;
    }
    memcpy(b->p + b->n, tail, (size_t)w);
    b->n += (size_t)w;
    return true;
}

int hc_tlm_build_nav(const hc_tlm_nav_t *n, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    buf[0] = '\0';
    bld_t b = { buf, 0, cap };

    /* ---- $HCLP1 : navigation + solution quality ---- */
    size_t s = b.n;
    if (put(&b, "$HCLP1,%lu,%lld,%d,%d,%d,%d,%d,",
            (unsigned long)n->seq, (long long)(n->t_us / 1000LL),
            n->valid ? 1 : 0, n->fix ? 1 : 0, n->mag_valid ? 1 : 0,
            n->decl_set ? 1 : 0, n->src)) {
        put_f(&b, n->hdg_true_deg, 2);    put(&b, ",");
        put_f(&b, n->hdg_mag_deg, 2);     put(&b, ",");
        put_f(&b, n->rot_degs, 3);        put(&b, ",");
        put_f(&b, n->roll_deg, 2);        put(&b, ",");
        put_f(&b, n->pitch_deg, 2);       put(&b, ",");
        put_f(&b, n->rms_cycles, 4);      put(&b, ",");
        put_f(&b, n->dd_sigma_cycles, 4); put(&b, ",");
        put_f(&b, n->worst_res_cycles, 4); put(&b, ",");
        put(&b, "%d,%d,%d,%d,%d,", n->nsat, n->ndd, n->nchan, n->n_inlier, n->n_outlier);
        put_f(&b, n->mag_hdg_deg, 2);     put(&b, ",");
        put_f(&b, n->b_norm_uT, 1);       put(&b, ",");
        put_f(&b, n->mag_temp_c, 1);      put(&b, ",");
        put(&b, "%d,%d,%d,%d,%d",
            n->n_ch_in, n->n_ch_snr, n->n_ch_pair, n->n_ch_geo, n->n_ch_elev);
        if (!finish(&b, s)) {
            b.n = s;
            buf[0] = '\0';
            return 0;
        }
    }

    /* ---- $HCLPI : IMU + magnetometer, raw enough to debug tilt compensation ---- */
    s = b.n;
    if (put(&b, "$HCLPI,")) {
        put_f(&b, n->roll_deg, 3);  put(&b, ",");
        put_f(&b, n->pitch_deg, 3); put(&b, ",");
        put_f(&b, n->gyro[0], 4);   put(&b, ",");
        put_f(&b, n->gyro[1], 4);   put(&b, ",");
        put_f(&b, n->gyro[2], 4);   put(&b, ",");
        put_f(&b, n->acc[0], 3);    put(&b, ",");
        put_f(&b, n->acc[1], 3);    put(&b, ",");
        put_f(&b, n->acc[2], 3);    put(&b, ",");
        put_f(&b, n->mag[0], 2);    put(&b, ",");
        put_f(&b, n->mag[1], 2);    put(&b, ",");
        put_f(&b, n->mag[2], 2);
        if (!finish(&b, s)) {
            b.n = s;              /* drop the IMU sentence, keep the nav one */
        }
    }
    return (int)b.n;
}

int hc_tlm_build_dbg(const hc_tlm_dbg_t *d, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    buf[0] = '\0';
    bld_t b = { buf, 0, cap };
    const size_t s = b.n;
    if (!put(&b, "$HCLXB,%lu,%lu,%lu,%lu,",
             (unsigned long)d->rx_bytes[0], (unsigned long)d->rx_bytes[1],
             (unsigned long)d->raw_epochs[0], (unsigned long)d->raw_epochs[1])) {
        return 0;
    }
    put(&b, "%lu,%lu,%lu,%lu,",
        (unsigned long)d->ckerr[0], (unsigned long)d->ckerr[1],
        (unsigned long)d->drop[0], (unsigned long)d->drop[1]);
    put(&b, "%lu,%lu,%lu,",
        (unsigned long)d->n2k_tx, (unsigned long)d->n2k_err, (unsigned long)d->nmea0183_tx);
    put(&b, "%lu,%lu,", (unsigned long)d->imu_err, (unsigned long)d->mag_err);
    put(&b, "%lu,%lu,%ld,%ld,%ld,",
        (unsigned long)d->pps_edges[0], (unsigned long)d->pps_edges[1],
        (long)d->pps_jitter_ns[0], (long)d->pps_jitter_ns[1], (long)d->pps_skew_ns);
    put_f(&b, d->vin_V, 2);
    put(&b, ",%u,%d,%d", (unsigned)d->stack_free_words, d->wifi_rssi, d->web_clients);
    put(&b, ",%lu,%lu,%lu,%lu,%lu,%lu",
        (unsigned long)d->n_chan[0], (unsigned long)d->best_cno[0],
        (unsigned long)d->best_snr[0], (unsigned long)d->n_chan[1],
        (unsigned long)d->best_cno[1], (unsigned long)d->best_snr[1]);
    put(&b, ",%u,%u", (unsigned)d->wifi_mode, (unsigned)d->ap_sta);
    if (!finish(&b, s)) {
        b.n = s;
    }
    return (int)b.n;
}

int hc_tlm_build_svs(const hc_tlm_sv_t *sv, int n, int per_sentence, uint32_t seq,
                     char *buf, size_t cap)
{
    if (!buf || cap == 0 || !sv) {
        return 0;
    }
    buf[0] = '\0';
    if (per_sentence < 1) {
        per_sentence = 1;
    }
    bld_t b = { buf, 0, cap };
    int idx = 0, group = 0;

    while (idx < n) {
        const size_t s = b.n;
        if (!put(&b, "$HCLS,%u,%d,%d,", (unsigned)(seq & 0xFF), group, n)) {
            break;
        }
        int k = 0;
        for (; k < per_sentence && idx < n; k++, idx++) {
            const hc_tlm_sv_t *r = &sv[idx];
            put(&b, "%u,%d,%d,%u,%u,%u,%04X,",
                r->sv, r->elev, r->azim, r->cno, r->snr, r->lock, r->sig);
            put_f(&b, r->carr_frac, 5);
            put(&b, ",%.1f", (double)r->pseudrange_m_km);
            if (idx + 1 < n && k + 1 < per_sentence) {
                put(&b, ";");          /* SV rows share one sentence; never a
                                        * trailing ';' - that would read as an
                                        * empty row on the PC side */
            }
        }
        if (!finish(&b, s)) {
            b.n = s;                   /* does not fit: stop, do not split a row */
            break;
        }
        group++;
    }
    return (int)b.n;
}

int hc_tlm_build_mag(uint32_t seq, int64_t t_us, const float mag[3],
                     char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    buf[0] = '\0';
    bld_t b = { buf, 0, cap };
    const size_t s = b.n;
    if (!put(&b, "$HCMAG,%lu,%lld,", (unsigned long)seq,
             (long long)(t_us / 1000LL))) {
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        put_f(&b, mag[i], 2);
        if (i < 2) {
            put(&b, ",");
        }
    }
    if (!finish(&b, s)) {
        return 0;
    }
    return (int)b.n;
}
