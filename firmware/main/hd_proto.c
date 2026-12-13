/**
 * hd_proto.c — TAU1201 / HD8040D binary protocol codec.
 * See hd_proto.h and FIRMWARE_SPEC.md §3 before changing anything here.
 */
#include <stdio.h>
#include <string.h>

#include "hd_proto.h"
#include "hc_types.h"
#include "esp_timer.h"

/* ---------------------------------------------------------------- little-endian load helpers
 * Xtensa's FPU cannot do unaligned float/double loads, so every multi-byte
 * field is copied through memcpy (the compiler folds it into byte loads). */
static inline uint16_t ld_u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline uint32_t ld_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline int16_t  ld_i16(const uint8_t *p) { int16_t  v; memcpy(&v, p, 2); return v; }
static inline int32_t  ld_i32(const uint8_t *p) { int32_t  v; memcpy(&v, p, 4); return v; }
static inline float    ld_f32(const uint8_t *p) { float    v; memcpy(&v, p, 4); return v; }
static inline double   ld_f64(const uint8_t *p) { double   v; memcpy(&v, p, 8); return v; }

/* ------------------------------------------------------------------ checksum */
void hd_fletcher8(const uint8_t *body, size_t n, uint8_t *cka, uint8_t *ckb)
{
    uint8_t a = 0, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (uint8_t)(a + body[i]);
        b = (uint8_t)(b + a);
    }
    *cka = a;
    *ckb = b;
}

/* ------------------------------------------------------------------ builders */
size_t hd_build(uint8_t *out, size_t out_cap, uint8_t cls, uint8_t id,
                const uint8_t *payload, size_t payload_len)
{
    const size_t total = 6u + payload_len + 2u;
    if (!out || out_cap < total || payload_len > 0xFFFFu) {
        return 0;
    }
    out[0] = HD_SYNC1;
    out[1] = HD_SYNC2;
    out[2] = cls;
    out[3] = id;
    out[4] = (uint8_t)(payload_len & 0xFF);
    out[5] = (uint8_t)(payload_len >> 8);
    if (payload_len && payload) {
        memcpy(&out[6], payload, payload_len);
    }
    uint8_t a, b;
    hd_fletcher8(&out[2], 4u + payload_len, &a, &b);
    out[6 + payload_len] = a;
    out[7 + payload_len] = b;
    return total;
}

/* -------------------------------------------------------------------- parser */
enum {
    ST_SYNC1 = 0,
    ST_SYNC2,
    ST_CLS,
    ST_ID,
    ST_LEN_LO,
    ST_LEN_HI,
    ST_PAYLOAD,
    ST_CKA,
    ST_CKB,
};

void hd_rx_init(hd_rx_t *rx, uint8_t *payload_store, uint16_t store_cap)
{
    memset(rx, 0, sizeof(*rx));
    rx->pay     = payload_store;
    rx->pay_cap = store_cap;
    rx->state   = ST_SYNC1;
}

bool hd_rx_byte(hd_rx_t *rx, uint8_t b, hd_msg_t *out)
{
    rx->n_bytes++;
    switch (rx->state) {
    case ST_SYNC1:
        if (b == HD_SYNC1) { rx->state = ST_SYNC2; }
        break;
    case ST_SYNC2:
        if (b == HD_SYNC2) { rx->state = ST_CLS; }
        else if (b == HD_SYNC1) { /* stay: F1 F1 D9 resync */ }
        else { rx->state = ST_SYNC1; }
        break;
    case ST_CLS:
        rx->cls = b; rx->cka = b; rx->ckb = b; rx->state = ST_ID;
        break;
    case ST_ID:
        rx->id = b; rx->cka = (uint8_t)(rx->cka + b); rx->ckb = (uint8_t)(rx->ckb + rx->cka);
        rx->state = ST_LEN_LO;
        break;
    case ST_LEN_LO:
        rx->len_lo = b;
        rx->cka = (uint8_t)(rx->cka + b); rx->ckb = (uint8_t)(rx->ckb + rx->cka);
        rx->state = ST_LEN_HI;
        break;
    case ST_LEN_HI:
        rx->cka = (uint8_t)(rx->cka + b); rx->ckb = (uint8_t)(rx->ckb + rx->cka);
        rx->len = (uint16_t)(rx->len_lo | ((uint16_t)b << 8));
        if (rx->len > rx->pay_cap) {           /* implausible / corrupt length */
            rx->n_lenerr++;
            rx->state = ST_SYNC1;
            break;
        }
        rx->idx = 0;
        rx->state = (rx->len == 0) ? ST_CKA : ST_PAYLOAD;
        break;
    case ST_PAYLOAD:
        rx->pay[rx->idx++] = b;
        rx->cka = (uint8_t)(rx->cka + b); rx->ckb = (uint8_t)(rx->ckb + rx->cka);
        if (rx->idx >= rx->len) { rx->state = ST_CKA; }
        break;
    case ST_CKA:
        if (b != rx->cka) { rx->n_ckerr++; rx->state = ST_SYNC1; break; }
        rx->state = ST_CKB;
        break;
    case ST_CKB:
        rx->state = ST_SYNC1;
        if (b != rx->ckb) { rx->n_ckerr++; break; }
        rx->n_ok++;
        rx->last_ok_us = esp_timer_get_time();
        if (out) {
            out->cls = rx->cls;
            out->id  = rx->id;
            out->len = rx->len;
            out->pay = rx->pay;
            return true;
        }
        break;
    default:
        rx->state = ST_SYNC1;
        break;
    }
    return false;
}

/* ----------------------------------------------------------- message decoders */
/**
 * SPEC §3.3 says the raw block is 260 + N x 48 bytes, and the firmware used to
 * assume exactly that.  Real HD8040D firmware disagrees: outdoors the payload
 * came back as 2034 B (ANT1) and 2042 B (ANT2) - neither is 260 + k*48 (their
 * difference, 8 B, is smaller than one record, so the *header itself* grows with
 * the channel count).  Rather than lose the carrier-phase observables, the
 * layout is fitted from the payload: candidate strides are tried, the header is
 * the only offset that divides the frame exactly, and the winner is the one
 * whose records actually look like tracking channels (PRN range, code/cycle
 * fractions inside [0,1)) together with a whole-second t_epoch.
 *
 * The SPEC layout is preferred whenever it fits and the records look sane, so a
 * TAU1201 with the documented 260 + N*48 framing is parsed unchanged.
 */
static const uint16_t s_rawx_strides[] = { 48, 40, 36, 32, 28, 24, 56, 64, 72, 80 };

static bool rawx_epoch_ok(double t)
{
    /* Not an integer second on this firmware: observed epochs are 629.100 s and
     * 636.100 s, i.e. a 0.1 s grid.  What matters is that both receivers print
     * the identical value, which is what hc_gnss_pair() matches on. */
    if (!(t > 0.0)) {
        return false;
    }
    const bool range = (t < 604801.0) || (t > 1.0e9 && t < 2.0e9);
    return range && fabs(t * 10.0 - floor(t * 10.0 + 0.5)) < 0.05;
}

/* One record slot, judged only on values that cannot be faked by noise. */
static bool rawx_rec_ok(const uint8_t *r, uint16_t stride)
{
    (void)stride;
    const uint16_t sv   = ld_u16(&r[0]);
    const float cf      = ld_f32(&r[8]);
    const float ph      = ld_f32(&r[12]);
    if (sv == 0 || sv > 255) {
        return false;
    }
    if (!(cf >= 0.0f && cf < 1.0f)) {
        return false;
    }
    if (!(ph > -1.001f && ph < 1.001f)) {
        return false;
    }
    return true;
}

/* SPEC §3.3 keeps a fixed-size channel array, so unused slots are all-zero. */
static bool rawx_rec_zero(const uint8_t *r, uint16_t stride)
{
    for (uint16_t i = 0; i < stride; i++) {
        if (r[i]) {
            return false;
        }
    }
    return true;
}

bool hd_rawx_fit(const hd_msg_t *m, hd_rawx_layout_t *out)
{
    if (!m || !out || m->len < 24) {
        if (out) { memset(out, 0, sizeof *out); }
        return false;
    }
    hd_rawx_layout_t best;
    memset(&best, 0, sizeof best);

    for (unsigned s = 0; s < sizeof s_rawx_strides / sizeof s_rawx_strides[0]; s++) {
        const uint16_t stride = s_rawx_strides[s];
        for (int n = 1; n * stride + 24 <= (int)m->len; n++) {
            const uint16_t hdr = (uint16_t)(m->len - n * stride);
            if (hdr < HD_RAWX_HDR_MIN_BYTES || hdr > 600) {
                continue;
            }
            /* Judge every slot: a plausible channel counts for, a zero-filled
             * (unused) slot is neutral, an implausible one is a hard strike. */
            int plaus = 0, bad = 0;
            for (int i = 0; i < n; i++) {
                const uint8_t *r = &m->pay[hdr + i * stride];
                if (rawx_rec_ok(r, stride)) {
                    plaus++;
                } else if (!rawx_rec_zero(r, stride)) {
                    bad++;
                }
            }
            if (plaus == 0 || bad * 4 > n) {      /* need >= 1 real channel and <= 25 % junk */
                continue;
            }
            hd_rawx_layout_t c = { hdr, stride, n, plaus, false };
            c.spec = (hdr == HD_RAWX_HDR_BYTES && stride == HD_RAWX_REC_BYTES);
            /* score: SPEC layout first, then more plausible channels, fewer junk
             * slots, and a header closer to the documented 260 B. */
            const int cs = (c.spec ? 1000000 : 0) + c.good * 1000 - bad * 4000 -
                           (int)abs((int)c.hdr - HD_RAWX_HDR_BYTES);
            const int bs = (best.spec ? 1000000 : 0) + best.good * 1000 -
                           (best.n ? 4000 * (best.n - best.good) : 0) -
                           (int)abs((int)best.hdr - HD_RAWX_HDR_BYTES);
            if (best.n == 0 || cs > bs) {
                best = c;
            }
        }
    }

    if (best.n == 0) {
        /* No record layout fits.  A short frame is normal while the receiver
         * tracks nothing, and its header fields are still readable. */
        memset(out, 0, sizeof *out);
        return rawx_epoch_ok(ld_f64(&m->pay[0]));
    }
    *out = best;
    return true;
}

uint16_t hd_rawx_header_len(const hd_msg_t *m)
{
    hd_rawx_layout_t l;
    if (!hd_rawx_fit(m, &l)) {
        return 0;
    }
    return l.hdr;
}

bool hd_parse_rawx(const hd_msg_t *m, double *t_epoch, double *t_rx,
                   hd_rawx_rec_t *recs, int max_recs, int *out_n)
{
    if (!m || m->len < 24 || !recs || max_recs <= 0) {
        return false;
    }
    hd_rawx_layout_t lay;
    const bool fitted = hd_rawx_fit(m, &lay);
    if (!fitted || lay.n == 0) {
        if (t_epoch) { *t_epoch = ld_f64(&m->pay[0]); }
        if (t_rx)    { *t_rx    = ld_f64(&m->pay[16]); }
        if (out_n)   { *out_n = 0; }
        return fitted || m->len >= 24;
    }
    const int nn = (lay.n > max_recs) ? max_recs : lay.n;

    if (t_epoch) { *t_epoch = ld_f64(&m->pay[0]); }
    if (t_rx)    { *t_rx    = ld_f64(&m->pay[16]); }

    for (int i = 0; i < nn; i++) {
        /* Records shorter than 48 B cannot hold the two doubles; parse only the
         * fields that exist and leave the rest at zero. */
        const uint8_t *r = &m->pay[lay.hdr + i * lay.stride];
        /* Codex 2026-12-05: the layout fit tolerates some junk. Keep those
         * slots unidentifiable and unlocked even when their SNR byte is high. */
        if (!rawx_rec_ok(r, lay.stride)) {
            memset(&recs[i], 0, sizeof recs[i]);
            continue;
        }
        recs[i].sv        = ld_u16(&r[0]);
        recs[i].sig       = ld_u16(&r[2]);
        recs[i].code_frac = ld_f32(&r[8]);
        recs[i].carr_frac = ld_f32(&r[12]);
        recs[i].h4        = 0;
        recs[i].bit_rate  = 0;
        recs[i].nco_carr  = 0.0;
        recs[i].nco_code  = 0.0;
        recs[i].lock      = 0;
        recs[i].snr       = 0;
        if (lay.stride >= HD_RAWX_REC_BYTES) {
            recs[i].h4        = ld_i16(&r[4]);
            recs[i].bit_rate  = ld_i16(&r[6]);
            recs[i].nco_carr  = ld_f64(&r[16]);
            recs[i].nco_code  = ld_f64(&r[24]);
            recs[i].lock      = r[45];
            recs[i].snr       = (uint8_t)(ld_u16(&r[46]) & 0xFF);
        }
    }
    if (out_n) { *out_n = nn; }
    return true;
}

bool hd_parse_svinfo(const hd_msg_t *m, uint32_t *iTOW,
                     hd_svinfo_rec_t *recs, int max_recs, int *out_n)
{
    if (!m || m->len < HD_SVINFO_HDR_BYTES || !recs || max_recs <= 0) {
        return false;
    }
    const uint32_t nch = ld_u32(&m->pay[4]);
    const int avail = (int)((m->len - HD_SVINFO_HDR_BYTES) / HD_SVINFO_REC_BYTES);
    if (iTOW) { *iTOW = ld_u32(&m->pay[0]); }
    if (nch == 0 || avail <= 0) {
        /* Valid 1 Hz epoch with nothing tracked (antenna open / cold start). */
        if (out_n) { *out_n = 0; }
        return true;
    }
    const int n = ((int)nch > avail) ? avail : (int)nch;
    const int nn = (n > max_recs) ? max_recs : n;

    for (int i = 0; i < nn; i++) {
        const uint8_t *r = &m->pay[HD_SVINFO_HDR_BYTES + i * HD_SVINFO_REC_BYTES];
        recs[i].svid       = ld_u16(&r[0]);
        recs[i].health     = r[2];
        recs[i].usable     = r[3];
        recs[i].cno        = r[4];
        recs[i].elev       = (int8_t)r[5];
        recs[i].azim       = ld_i16(&r[6]);
        recs[i].prr_cm     = ld_i32(&r[8]);
        recs[i].doppler    = ld_f32(&r[12]);
        recs[i].pseudorange= ld_f64(&r[16]);
    }
    if (out_n) { *out_n = nn; }
    return true;
}

/* -------------------------------------------------------------- signal table */
bool hd_sig_is_l5(uint16_t sig) { return (sig & HD_SIG_L5_MASK) != 0; }
bool hd_sig_is_bds(uint16_t sig) { return (sig & HD_SIG_CONS_MASK) == HD_SIG_BDS; }

bool hd_sig_is_b1i(uint16_t sig)
{
    /* 0x0420 is BDS B2a: same constellation, L5 band, different wavelength. */
    if (hd_sig_is_l5(sig)) {
        return false;
    }
    return sig == HD_SIG_B1I_MEO || sig == HD_SIG_B1I_GEO;
}

float hd_sig_wavelength(uint16_t sig)
{
    /* Band first: 0x0420 is BDS B2a (1176.45 MHz), not B1I. */
    if (hd_sig_is_l5(sig))  { return HC_LAMBDA_L5;  }
    if (hd_sig_is_b1i(sig)) { return HC_LAMBDA_B1I; }
    return HC_LAMBDA_L1;
}

uint16_t hd_sig_group(uint16_t sig) { return (sig == HD_SIG_B1I_GEO) ? HD_SIG_B1I_MEO : sig; }

uint16_t hd_sv_key(uint16_t sv, uint16_t sig)
{
    /* 0x01 0x30 reports BDS as 200+PRN while 0x02 0x57 reports raw PRN. */
    return hd_sig_is_bds(sig) ? (uint16_t)(200u + sv) : sv;
}

static bool b_claimed(const int *map_a_to_b, int na, int j)
{
    if (!map_a_to_b) {
        return false;
    }
    for (int i = 0; i < na; i++) {
        if (map_a_to_b[i] == j) {
            return true;
        }
    }
    return false;
}

int hd_chan_pair(const hd_chan_id_t *a, int na, const hd_chan_id_t *b, int nb,
                 int *map_a_to_b, hd_chan_match_t *st)
{
    hd_chan_match_t s;
    memset(&s, 0, sizeof s);

    s.only_a = na;
    s.only_b = nb;
    for (int i = 0; i < na; i++) {
        if (map_a_to_b) {
            map_a_to_b[i] = -1;
        }
    }

    for (int i = 0; i < na; i++) {
        if (a[i].key == 0) {
            continue;                    /* not identifiable */
        }
        const uint16_t g = hd_sig_group(a[i].sig);
        int best = -1;
        for (int j = 0; j < nb; j++) {
            /* Satellite AND signal group. hd_sv_key() does not carry the signal, so
             * comparing keys alone would pair GPS 5 on L1CA with GPS 5 on L5: two
             * different RF chains, different wavelengths and different hardware
             * delays, therefore not a double difference of anything. */
            if (b[j].key != a[i].key || hd_sig_group(b[j].sig) != g) {
                continue;
            }
            if (b_claimed(map_a_to_b, na, j)) {
                continue;                /* already claimed */
            }
            if (best < 0 || b[j].snr > b[best].snr) {
                best = j;                /* strongest copy wins */
            }
        }
        if (best < 0) {
            continue;
        }
        if (map_a_to_b) {
            map_a_to_b[i] = best;
        }
        s.n_matched++;
        s.only_a--;
        s.only_b--;
    }

    /* Same satellite AND same signal reported twice inside one block: either two RF
     * chains or a decoder artefact. Either way it must be counted, never matched
     * twice. */
    for (int i = 0; i < na; i++) {
        for (int j = i + 1; j < na; j++) {
            if (a[i].key && a[j].key && a[i].key == a[j].key &&
                hd_sig_group(a[i].sig) == hd_sig_group(a[j].sig)) {
                s.dup_a++;
            }
        }
    }
    for (int i = 0; i < nb; i++) {
        for (int j = i + 1; j < nb; j++) {
            if (b[i].key && b[j].key && b[i].key == b[j].key &&
                hd_sig_group(b[i].sig) == hd_sig_group(b[j].sig)) {
                s.dup_b++;
            }
        }
    }

    /* The sv range of what did NOT match.  A numbering-convention mismatch shows up
     * here as two disjoint ranges (1..13 on one side against 201..207 on the other),
     * which is the only way it becomes visible on the bench: silently dropping those
     * satellites is what makes the double-difference set look smaller for no
     * stated reason. */
    int lo = 0, hi = 0, have = 0;
    for (int i = 0; i < na; i++) {
        if (map_a_to_b && map_a_to_b[i] >= 0) {
            continue;
        }
        if (!have || a[i].sv < lo) { lo = a[i].sv; }
        if (!have || a[i].sv > hi) { hi = a[i].sv; }
        have = 1;
    }
    s.sv_min_a = have ? lo : 0;
    s.sv_max_a = have ? hi : 0;

    lo = 0; hi = 0; have = 0;
    for (int j = 0; j < nb; j++) {
        int taken = 0;
        for (int i = 0; i < na; i++) {
            if (map_a_to_b && map_a_to_b[i] == j) { taken = 1; break; }
        }
        if (taken) {
            continue;
        }
        if (!have || b[j].sv < lo) { lo = b[j].sv; }
        if (!have || b[j].sv > hi) { hi = b[j].sv; }
        have = 1;
    }
    s.sv_min_b = have ? lo : 0;
    s.sv_max_b = have ? hi : 0;

    if (st) {
        *st = s;
    }
    return s.n_matched;
}

const char *hd_sig_name(uint16_t sig)
{
    switch (sig) {
    case 0x0002: return "GPS-L1CA";
    case 0x0402: return "GPS-L5";
    case 0x0004: return "QZS-L1CA";
    case 0x0005: return "QZS-L1S";
    case 0x0404: return "QZS-L5";
    case 0x0405: return "QZS-L5S";
    case 0x0009: return "SBAS-L1";
    case 0x0010: return "GAL-E1";
    case 0x0410: return "GAL-E5a";
    case 0x0020: return "BDS-B1I";
    case 0x0021: return "BDS-B1I(GEO)";
    case 0x0420: return "BDS-B2a(L5)";
    default:     return "other";
    }
}

/* ---------------------------------------------------------------- self test */
/* ------------------------------------------------------- receiver position */
static uint32_t hd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

bool hd_parse_posllh(const uint8_t *pay, size_t len, hd_pos_t *out)
{
    if (!pay || !out || len < 28) {
        return false;
    }
    hd_pos_t p;
    p.itow_ms = hd_le32(pay);
    p.lon_deg = (double)(int32_t)hd_le32(pay + 4) * 1e-7;
    p.lat_deg = (double)(int32_t)hd_le32(pay + 8) * 1e-7;
    p.alt_m   = (float)(int32_t)hd_le32(pay + 12) * 1e-3f;
    p.hmsl_m  = (float)(int32_t)hd_le32(pay + 16) * 1e-3f;
    p.hacc_m  = (float)hd_le32(pay + 20) * 1e-3f;
    p.vacc_m  = (float)hd_le32(pay + 24) * 1e-3f;

    /* No fix: the module emits zeros (and sometimes garbage in the accuracy
     * fields). Anything outside the plausible box is refused too - a flipped
     * bit must not put the boat in the Pacific. */
    if (p.lat_deg == 0.0 || p.lon_deg == 0.0) {
        return false;
    }
    if (!(p.lat_deg >= -90.0 && p.lat_deg <= 90.0) ||
        !(p.lon_deg >= -180.0 && p.lon_deg <= 180.0)) {
        return false;
    }
    if (!(p.alt_m > -1000.0f && p.alt_m < 20000.0f)) {
        return false;
    }
    *out = p;
    return true;
}

/* GPS-UTC leap seconds, valid since 2017-01-01. The module's time messages are
 * not in the shipped message set (class 0x01 id 0x09 is NAKed), so the offset
 * cannot be read: it is carried as a constant and called out here. A future
 * leap second changes this one line, and a GGA time that is a few seconds off
 * shifts a fix by tens of metres at sea - hence the comment, not silence. */
#define HD_GPS_LEAP_MS 18000u

size_t hd_build_gga(const hd_pos_t *pos, int nsv, float hdop, char *out, size_t cap)
{
    if (!pos || !out || cap < 40) {
        return 0;
    }
    if (!(pos->lat_deg >= -90.0 && pos->lat_deg <= 90.0) ||
        !(pos->lon_deg >= -180.0 && pos->lon_deg <= 180.0)) {
        return 0;
    }

    /* UTC time of day from GPS time of week (field 1). */
    const uint32_t tod = (pos->itow_ms + 86400000u - HD_GPS_LEAP_MS) % 86400000u;
    const uint32_t hh = tod / 3600000u;
    const uint32_t mm = (tod / 60000u) % 60u;
    const double   ss = (double)(tod % 60000u) / 1000.0;

    /* ddmm.mmmm / dddmm.mmmm with the hemisphere in the next field. */
    const double lat = (pos->lat_deg < 0.0) ? -pos->lat_deg : pos->lat_deg;
    const double lon = (pos->lon_deg < 0.0) ? -pos->lon_deg : pos->lon_deg;
    const int lat_d = (int)lat, lon_d = (int)lon;
    const double lat_m = (lat - (double)lat_d) * 60.0;
    const double lon_m = (lon - (double)lon_d) * 60.0;

    /* Field 6 is the fix quality. 1 = single (SPS): this is the module's own
     * point solution, and nothing in the shipped message set tells us whether
     * it is augmented or RTK-fixed, so we do not claim more than that. The
     * compass's own carrier-phase status is reported separately in HDT/ROT. */
    const char hpat = (pos->lat_deg < 0.0) ? 'S' : 'N';
    const char hlon = (pos->lon_deg < 0.0) ? 'W' : 'E';
    char hdop_s[8];
    if (hdop >= 0.0f) {
        snprintf(hdop_s, sizeof hdop_s, "%.2f", (double)hdop);
    } else {
        hdop_s[0] = 0;                      /* empty field, not a made-up value */
    }

    const int n = snprintf(out, cap,
                           "GNGGA,%02u%02u%06.3f,%02d%010.7f,%c,%03d%010.7f,%c,1,%02d,%s,%.2f,M,%.2f,M,,",
                           (unsigned)hh, (unsigned)mm, ss,
                           lat_d, lat_m, hpat, lon_d, lon_m, hlon,
                           (nsv < 0) ? 0 : ((nsv > 99) ? 99 : nsv),
                           hdop_s, (double)pos->hmsl_m,
                           (double)(pos->alt_m - pos->hmsl_m));
    if (n <= 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

int hd_selftest(void)
{
    struct { const char *name; uint8_t cls, id; const uint8_t *pay; uint8_t paylen;
             const uint8_t ref[16]; uint8_t reflen; } cases[] = {
        { "MON-VER", HD_CLS_MON, HD_ID_MON_VER, NULL, 0,
          {0xF1,0xD9,0x0A,0x04,0x00,0x00,0x0E,0x34}, 8 },
        { "RAW on",  HD_CLS_RXM, HD_ID_CFG_RAW, (const uint8_t *)"\x01", 1,
          {0xF1,0xD9,0x02,0x01,0x01,0x00,0x01,0x05,0x12}, 9 },
        { "RAW off", HD_CLS_RXM, HD_ID_CFG_RAW, (const uint8_t *)"\x00", 1,
          {0xF1,0xD9,0x02,0x01,0x01,0x00,0x00,0x04,0x11}, 9 },
        { "SVINFO on", HD_CLS_CFG, HD_ID_CFG_MSG, (const uint8_t *)"\x01\x30\x01", 3,
          {0xF1,0xD9,0x06,0x01,0x03,0x00,0x01,0x30,0x01,0x3C,0xA3}, 11 },
        { "SVINFO off", HD_CLS_CFG, HD_ID_CFG_MSG, (const uint8_t *)"\x01\x30\x00", 3,
          {0xF1,0xD9,0x06,0x01,0x03,0x00,0x01,0x30,0x00,0x3B,0xA2}, 11 },
    };

    int fails = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t buf[24];
        const size_t n = hd_build(buf, sizeof(buf), cases[i].cls, cases[i].id,
                                  cases[i].pay, cases[i].paylen);
        if (n != cases[i].reflen || memcmp(buf, cases[i].ref, n) != 0) {
            fails++;
        }
    }

    /* Wrap maths self test lives in hc_types users; keep protocol here. */
    return fails;
}
