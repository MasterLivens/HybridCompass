/**
 * gnss_rx.h — dual TAU1201 receiver collector (SPEC §3 + §5.1 "task_gnss_rx").
 *
 * Two UART tasks (DMA RX, 8 kB buffers) decode the HD binary stream
 * (0x02 0x57 raw carrier phase + 0x01 0x30 pseudorange/look angles) plus the
 * interleaved NMEA GGA/RMC/ZDA sentences, and publish one epoch per receiver
 * behind a mutex for the solver task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "hd_proto.h"

#define HC_MAX_CHAN      64     /* SPEC §3.3 predicts 17..25, but the shipped module
                                 * fills a 2204 B raw block => ~40 channels */
#define HC_MAX_SV        64
#define HC_MAX_SENT_LEN  128    /* NMEA 0183 max payload = 82 chars            */

typedef struct {
    uint16_t sv, sig;
    uint16_t key;           /* join key against 0x01 0x30 (BDS = 200+PRN)   */
    float    carr_frac;     /* fractional carrier phase, cycles             */
    float    code_frac;
    double   nco_carr;      /* f_IF + Doppler                               */
    uint8_t  lock;
    uint8_t  snr;           /* dB-Hz                                        */
} hc_chan_obs_t;

typedef struct {
    uint16_t key;
    uint8_t  cno;
    int8_t   elev;          /* deg   */
    int16_t  azim;          /* deg   */
    double   pseudorange;   /* m     */
    float    doppler;       /* m/s   */
} hc_geo_t;

/** One receiver's observation set for one second-aligned epoch. */
typedef struct {
    bool     have_raw;
    bool     have_geo;
    double   t_epoch;       /* receiver's own 1 Hz epoch stamp (s); NOT the
                             * pairing key on its own - see pps_* below      */
    /* Which locally captured 1PPS edge this block belongs to. That edge, not the
     * receiver's private epoch counter, is what proves two blocks are the same
     * physical instant (hc_timebase.h). Zero when the pulse is not wired. */
    uint32_t pps_edges;     /* 1PPS edges counted for this antenna           */
    int64_t  pps_edge_us;   /* esp_timer time of the edge this block follows */
    bool     pps_locked;    /* that pulse stream is locked (hc_pps)          */
    double   t_rx;          /* local hardware latch time (s)            */
    uint32_t iTOW;          /* ms, from 0x01 0x30                       */
    int64_t  stamp_us;      /* esp_timer time of arrival                */
    uint16_t nchan;
    uint16_t ngeo;
    hc_chan_obs_t chan[HC_MAX_CHAN];
    hc_geo_t      geo[HC_MAX_SV];
    /* Position/fix status taken from NMEA, if the receiver ever speaks it. This
     * module does not (NMEA output cannot be enabled), so the position comes from
     * NAV-POSLLH instead - see hc_gnss_t.pos. */
    uint8_t  fix_quality;   /* 0 none, 1 SPS, 2 DGPS, 4 RTK, 5 float RTK */
    uint8_t  n_sats_nmea;
    uint8_t  nmea_valid;    /* at least one good sentence seen            */
    uint8_t  lat_hemi, lon_hemi;
    double   lat_deg, lon_deg, alt_m;
    float    hdop;
    uint32_t tow_utc_ms;    /* from GGA/RMC time-of-day, ms past midnight */
} hc_epoch_t;

typedef struct {
    int          ant;        /* 0 = GNSS1 (stern/aft), 1 = GNSS2 (bow)     */
    uart_port_t  port;
    int          tx_pin, rx_pin, pps_pin;
    hd_rx_t      rx;
    uint8_t     *paybuf;
    hc_epoch_t   ep;
    SemaphoreHandle_t lock;
    /* NMEA capture state */
    char     line[HC_MAX_SENT_LEN];
    uint16_t llen;
    bool     in_line;
    /* statistics */
    volatile uint32_t n_raw, n_geo, n_nmea, n_ckerr;
    volatile uint32_t n_raw_empty;  /* rawx epochs with zero tracked channels   */
    volatile uint16_t rawx_hdr;     /* header size the module actually uses     */
    volatile uint16_t rawx_stride;  /* record stride it uses (bytes)            */
    volatile uint8_t  rawx_logged;  /* how often the layout has been logged     */
    volatile uint32_t n_bytes;      /* raw UART bytes received (bring-up)     */
    /* UART load over the last window, published by the RX task: bytes/s and the
     * share of CONFIG_HC_GNSS_BAUD. Answers "is the serial link the bottleneck?"
     * from the log/page instead of by arithmetic. */
    volatile float bus_kbps;
    volatile int   bus_pct;
    int64_t  bus_t0;                /* window start (us)                       */
    uint32_t bus_n0;                /* n_bytes at window start                 */
    /* Optional text-command tap on the same lines (CONFIG_HC_CMD_ENABLE_UART):
     * '$STAT' (plus CR) typed into the GNSS RX pin answers on its TX pin. */
    bool     cmd_active;
    uint16_t cmd_n;
    char     cmd[96];
    uint8_t           peek[32];     /* first bytes seen on the wire, for debug */
    volatile uint32_t n_peek;
    volatile int64_t  last_raw_us;
    volatile bool     stream_enabled;
    TaskHandle_t      task;
    /* last good GGA sentence body (pass-through for NMEA0183) */
    char     gga[HC_MAX_SENT_LEN];
    bool     gga_valid;
    /* Acknowledgement of the last config frame, read by the 'HDSEND' probe: the
     * module answers ACK-OK / ACK-NAK asynchronously on the same wire. */
    volatile uint32_t n_ack_ok, n_ack_nak;
    volatile uint8_t  ack_cls, ack_id, ack_nak;
    /* The receiver's own position fix (NAV-POSLLH, 0x01 0x02), decoded by
     * hd_parse_posllh(). Trusted only while hc_gnss_position() says it is fresh:
     * an antenna that stopped answering must not keep reporting yesterday's
     * coordinates. This is also what drives the GGA sentence on the 0183 port -
     * the module refuses to speak NMEA (class 0x0E is NAKed) but does stream its
     * solution in binary, and binary is the more consistent source anyway. */
    hd_pos_t pos;
    int64_t  pos_last_us;
} hc_gnss_t;

extern hc_gnss_t g_gnss[2];

#ifdef __cplusplus
extern "C" {
#endif

/** Install UART + start the receiver task for one antenna. */
esp_err_t hc_gnss_start(int ant);

/** Copy the freshest epoch of one receiver (thread safe). false = no data. */
bool hc_gnss_snapshot(int ant, hc_epoch_t *out);

/**
 * Fetch both receivers only when they are provably the same physical instant:
 * both younger than age_tol_ms, both tied to the SAME locally captured 1PPS edge,
 * and each receiver's rawx epoch base proven to follow its own pulse.
 * hc_timebase.h explains why the receivers' own epoch counters are not enough.
 */
bool hc_gnss_pair(hc_epoch_t *e1, hc_epoch_t *e2, double *dt_epoch, int age_tol_ms);

/* Why the last pairing attempt worked or did not.  A NaN heading on the debug
 * page is useless unless you can tell WHICH gate stopped it: no rawx from one
 * receiver, an epoch that went stale, or the two receivers sitting on different
 * measurement epochs.  Recorded by hc_gnss_pair() itself, read by the log and
 * the web page. */
typedef struct {
    double   t1, t2, dt_s;      /* receiver measurement epochs, GPS TOW seconds */
    int      age1_ms, age2_ms;  /* age of each receiver's newest epoch          */
    int      n_chan1, n_chan2;  /* raw channels in each of those epochs         */
    uint32_t n_ok, n_fail;
    const char *why;            /* see hc_timebase.h for the reasons */
    /* The 1PPS view of the same decision: what the pulse difference was, whether
     * each receiver's epoch base was proven to follow its own pulse, and how many
     * of those checks passed. This is what tells you WHY there is no GNSS angle. */
    bool      used_pps;         /* false = pulses unusable, nothing paired */
    double    dt_pps_ms;        /* a1 edge minus a2 edge                   */
    long      edge_diff;        /* whole seconds between the two pulses    */
    uint32_t  pps_edges1, pps_edges2;   /* which pulse each block followed    */
    bool      lock1, lock2;     /* rawx epoch tracks own 1PPS              */
    uint32_t  lock_ok1, lock_bad1, lock_ok2, lock_bad2;
    double    resid1_ms, resid2_ms;   /* last epoch-step vs pulse-step residual */
    double    emit1_ms, emit2_ms;     /* block arrival after its own pulse      */
} hc_pair_diag_t;
void hc_gnss_pair_diag(hc_pair_diag_t *out);

/** Send the SPEC §3.2 enable frames (raw carrier + NAV-SVINFO). */
esp_err_t hc_gnss_enable_stream(int ant, bool enable);

/** Copy the last valid GGA sentence body (without '$'), for pass-through. */
bool hc_gnss_last_gga(int ant, char *out, size_t outcap);

/** Ask for the module firmware version (MON-VER); reply is logged by the task. */
esp_err_t hc_gnss_query_version(int ant);

/** Hardware-reset the GNSS module(s) if a reset GPIO is wired (active-low
 * RESET_N on the main LC29H). Returns ESP_ERR_NOT_SUPPORTED when not wired. */
esp_err_t hc_gnss_hw_reset(void);

/**
 * Send one arbitrary protocol frame to a receiver (bench probe of the module's
 * configuration surface: which messages can be switched on, e.g. a position/velocity
 * solution or NMEA GGA). The answer is an asynchronous ACK-OK / ACK-NAK; read it with
 * hc_gnss_wait_ack(), passing the counters sampled just before sending.
 */
esp_err_t hc_gnss_send_raw(int ant, uint8_t cls, uint8_t id,
                           const uint8_t *pay, size_t pay_len);

/** Counters of pending-free ACK state, for hc_gnss_send_raw()/wait_ack pairs. */
void hc_gnss_ack_counters(int ant, uint32_t *ok, uint32_t *nak);

/** true = an acknowledgement arrived; *nak reports which one. false = timeout. */
bool hc_gnss_wait_ack(int ant, uint32_t ok_before, uint32_t nak_before,
                      int timeout_ms, bool *nak, uint8_t *cls, uint8_t *id);

/** One line listing the class/ids the receiver has sent, with counts, e.g.
 *  "02/57 x120(2308B) 01/30 x120(584B)". */
int hc_gnss_seen_ids(int ant, char *out, size_t cap);

/** The receiver's own position. false = never received, older than max_age_ms
 *  (0 = any age), or it failed a range check. */
bool hc_gnss_position(int ant, hd_pos_t *out, int max_age_ms, int *age_ms);

/** 'GNGGA,...' sentence body built from that position plus the satellites this
 *  receiver is tracking. false = no fresh position. */
bool hc_gnss_gga(int ant, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
