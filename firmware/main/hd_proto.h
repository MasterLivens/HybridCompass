/**
 * hd_proto.h — Allystar HD8040D / TAU1201 binary protocol (Class/ID framing).
 *
 * Frame:  F1 D9 | Class | ID | Len(2, LE) | Payload | CK_A | CK_B
 * Fletcher-8 over [Class .. last payload byte].
 *
 * All offsets/lengths below were validated on real hardware by
 * hardware/scripts/tau1201_phase_monitor.py (SPEC §3) — hd_selftest() re-checks
 * the five documented command frames against hd_build() on every boot.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define HD_SYNC1            0xF1
#define HD_SYNC2            0xD9
#define HD_MAX_PAYLOAD      4096u   /* SPEC §3.3 predicts 260 + 48*N <= 1460 B, but the
                                     * shipped HD8040D firmware sends 2204 B raw blocks
                                     * (measured on the bench) and more with every
                                     * constellation enabled; anything above this is
                                     * silently dropped as a length error, which looks
                                     * exactly like "no raw data". */

/* Message ids actually used by the firmware */
#define HD_CLS_NAV          0x01
#define HD_ID_NAV_SVINFO    0x30    /* pseudorange + elevation/azimuth          */
#define HD_ID_NAV_POSLLH    0x02    /* receiver position, u-blox V3 layout      */
#define HD_CLS_RXM          0x02
#define HD_ID_RXM_RAWX      0x57    /* dual-fractional carrier phase block      */
#define HD_CLS_CFG          0x06
#define HD_ID_CFG_MSG       0x01    /* message enable/disable                   */
#define HD_ID_CFG_RAW       0x01    /* raw channel enable/disable (class 0x02)  */
#define HD_CLS_MON          0x0A
#define HD_ID_MON_VER       0x04

/* 0x02 0x57 layout */
#define HD_RAWX_HDR_BYTES   260   /* full multi-constellation header            */
#define HD_RAWX_HDR_MIN_BYTES 94  /* short header seen while few/no channels are
                                   * tracked (94 B = 0 records, 142 B = 1)      */
#define HD_RAWX_REC_BYTES    48

/* 0x01 0x30 layout */
#define HD_SVINFO_HDR_BYTES   8
#define HD_SVINFO_REC_BYTES  24

/* sig field bit layout (measured): bit10 = "L5/B2a/E5a band", low byte = band */
#define HD_SIG_BAND_MASK    0x00FF
#define HD_SIG_L5_MASK      0x0400
#define HD_SIG_CONS_MASK    0x00F0
#define HD_SIG_BDS          0x0020
/* 0x0020 = BDS B1I (MEO/IGSO), 0x0021 = BDS B1I (GEO): same RF chain, same
 * frequency, so the two may be double-differenced against each other. */
#define HD_SIG_B1I_MEO      0x0020
#define HD_SIG_B1I_GEO      0x0021

typedef struct {
    uint8_t        cls, id;
    uint16_t       len;
    const uint8_t *pay;
} hd_msg_t;

/** Incremental frame decoder. Feed raw UART bytes; one hd_msg_t per callback. */
typedef struct {
    uint8_t  state;
    uint8_t  cls, id;
    uint8_t  len_lo;
    uint16_t len, idx;
    uint8_t  cka, ckb;          /* running Fletcher-8 */
    uint8_t *pay;
    uint16_t pay_cap;
    /* statistics (never cleared) */
    uint32_t n_ok, n_ckerr, n_over, n_lenerr, n_bytes;
    int64_t  last_ok_us;
} hd_rx_t;

typedef struct {
    uint16_t sv;
    uint16_t sig;
    int16_t  h4;
    int16_t  bit_rate;
    float    code_frac;
    float    carr_frac;     /* core observable: 0..1 cycle */
    double   nco_carr;      /* f_IF + Doppler, Hz */
    double   nco_code;
    uint8_t  lock;
    uint8_t  snr;           /* dB-Hz, low byte of h46 */
} hd_rawx_rec_t;

/* 0x01 0x30 channel record (24 B stride, fields at the measured offsets:
 * +0 u16 svid, +2 u8, +3 u8, +4 u8 cno, +5 i8 elev, +6 i16 azim,
 *  +8 i32, +12 f32 doppler, +16 f64 pseudorange)  */
typedef struct {
    uint16_t svid;          /* GPS 1..32, QZSS 193..199, BDS = 200 + PRN */
    uint8_t  health;
    uint8_t  usable;
    uint8_t  cno;           /* dB-Hz */
    int8_t   elev;          /* degrees, 0..90 */
    int16_t  azim;          /* degrees */
    int32_t  prr_cm;        /* pseudorange rate */
    float    doppler;       /* m/s */
    double   pseudorange;   /* metres, 2.0e7..3.8e7 */
} hd_svinfo_rec_t;

#ifdef __cplusplus
extern "C" {
#endif

void hd_rx_init(hd_rx_t *rx, uint8_t *payload_store, uint16_t store_cap);

/**
 * Feed one received byte.  When a complete, checksum-verified frame arrives,
 * *out is filled (payload points into rx->pay) and true is returned.
 */
bool hd_rx_byte(hd_rx_t *rx, uint8_t b, hd_msg_t *out);

/** Fletcher-8 over body. */
void hd_fletcher8(const uint8_t *body, size_t n, uint8_t *cka, uint8_t *ckb);

/** Build a frame into out[]; returns total length, 0 on overflow. */
size_t hd_build(uint8_t *out, size_t out_cap, uint8_t cls, uint8_t id,
                const uint8_t *payload, size_t payload_len);

/**
 * Header length actually used by a raw block (0 = no record layout fits the
 * length).  Resolved by hd_rawx_fit(): SPEC §3.3 says 260 + N*48, but the
 * shipped HD8040D firmware uses other strides/headers, so the layout is fitted
 * from the payload and the SPEC framing is only preferred, not assumed.
 */
uint16_t hd_rawx_header_len(const hd_msg_t *m);

/* Layout fitted from one frame: where the channel records start, their stride,
 * how many there are and how many pass the sanity test. */
typedef struct {
    uint16_t hdr;
    uint16_t stride;
    int      n;
    int      good;
    bool     spec;      /* matches SPEC §3.3: 260 + N*48 */
} hd_rawx_layout_t;

/** Fit the record layout of one raw block. false = nothing fits (the receiver
 *  sends such frames while it tracks nothing). */
bool hd_rawx_fit(const hd_msg_t *m, hd_rawx_layout_t *out);

/** Decode helpers (return false on short/invalid payload). n_out == 0 means a
 * valid epoch with no tracked channels. */
bool hd_parse_rawx(const hd_msg_t *m, double *t_epoch, double *t_rx,
                   hd_rawx_rec_t *recs, int max_recs, int *out_n);
bool hd_parse_svinfo(const hd_msg_t *m, uint32_t *iTOW,
                     hd_svinfo_rec_t *recs, int max_recs, int *out_n);

/** Signal helpers */
bool  hd_sig_is_l5(uint16_t sig);
bool  hd_sig_is_bds(uint16_t sig);
bool  hd_sig_is_b1i(uint16_t sig);
float hd_sig_wavelength(uint16_t sig);

/**
 * Signals that may be double-differenced against each other. Two channels share
 * a valid double difference only if both receivers measure them on the same RF
 * chain at the same frequency: a receiver clock offset enters the observable as
 * f*dt, so differencing L5 against L1 leaves (f_L1 - f_L5)*dt behind, and at the
 * 399 MHz between those bands that is 0.4 cycle per nanosecond of clock error.
 * Inter-signal hardware biases do not cancel across groups either. Group by
 * signal; B1I MEO/IGSO and B1I GEO join one group because they are the same
 * channel of the same chain.
 */
uint16_t hd_sig_group(uint16_t sig);

/* ---- matching one satellite's channel between the two receivers (SPEC 5.2) ----
 *
 * Both receivers must be looking at the same satellite on the same signal before
 * anything can be double-differenced, and getting this wrong is not a gentle
 * error: pairing the wrong pair produces a double difference that is not a double
 * difference, whose residual the outlier logic then "explains" by throwing it away.
 *
 * The key is (sv, signal group).  It is NOT svid alone: the same satellite tracked
 * on two signals would otherwise collide, and the review's evidence is that this
 * receiver family does not number satellites consistently between message types
 * (BDS GEO appear as 200+PRN in 0x01 0x30, and 1..13 / 129..135 style numbering
 * shows up elsewhere).  If the two receivers disagree about the number, that
 * satellite simply will not match - and the counts below say so out loud instead of
 * quietly dropping satellites from the fix. */
typedef struct {
    int n_matched;      /* channels present on both sides with the same key   */
    int only_a;         /* keys found in A only                               */
    int only_b;
    int dup_a, dup_b;   /* a block reporting the same key twice (rare, must not
                         * be matched twice: the strongest copy is kept)      */
    int sv_min_a, sv_max_a;   /* sv range of A's UNMATCHED channels: this is the
                               * evidence for a numbering-convention mismatch   */
    int sv_min_b, sv_max_b;
} hd_chan_match_t;

/* One channel as seen by the matcher: enough to identify it and to pick a copy. */
typedef struct {
    uint16_t key;       /* hd_sv_key(sv, sig) - the identity used everywhere   */
    uint16_t sv;        /* as the receiver wrote it, for the diagnostics only  */
    uint16_t sig;
    int8_t   snr;       /* dB-Hz; the stronger copy wins a duplicate           */
} hd_chan_id_t;

/** Match two raw blocks channel by channel.  map_a_to_b[i] = index in B, or -1.
 *  map_a_to_b must hold `na` entries. */
int hd_chan_pair(const hd_chan_id_t *a, int na, const hd_chan_id_t *b, int nb,
                 int *map_a_to_b, hd_chan_match_t *st);
/** Key used to join a 0x02 0x57 channel with its 0x01 0x30 entry. */
uint16_t hd_sv_key(uint16_t sv, uint16_t sig);
const char *hd_sig_name(uint16_t sig);

/**
 * Re-verify the five hex frames documented in SPEC §3.2 against hd_build().
 * Returns the number of mismatches (0 == protocol port is trustworthy).
 */
/* Receiver position, from NAV-POSLLH (0x01 0x02). */
typedef struct {
    double   lat_deg, lon_deg;
    float    alt_m;        /* height above the WGS84 ellipsoid, m  */
    float    hmsl_m;       /* height above mean sea level, m       */
    float    hacc_m, vacc_m;
    uint32_t itow_ms;      /* GPS time of week, ms (NOT UTC)       */
} hd_pos_t;

/** Decode NAV-POSLLH. false = too short, or the values are not a position
 *  (the module keeps sending the message with zeros while it has no fix).
 *  Layout is u-blox V3, confirmed on the bench against known coordinates:
 *  iTOW(u32) lon(i32,1e-7deg) lat(i32,1e-7deg) height(i32,mm) hMSL(i32,mm)
 *  hAcc(u32,mm) vAcc(u32,mm). */
bool hd_parse_posllh(const uint8_t *pay, size_t len, hd_pos_t *out);

/** Build a 'GNGGA,...' sentence body (no '$', no checksum - nav_out adds them)
 *  from a decoded position. hdop is passed in, <0 leaves the field empty.
 *  Returns the number of characters written, 0 if the position is unusable. */
size_t hd_build_gga(const hd_pos_t *pos, int nsv, float hdop, char *out, size_t cap);

int hd_selftest(void);

#ifdef __cplusplus
}
#endif
