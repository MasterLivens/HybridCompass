/**
 * hc_tlm.h — builds the proprietary debug sentences pushed over UDP (PROTOCOL.md).
 *
 * Pure string formatting: no sockets, no FreeRTOS, no ESP-IDF. That is on
 * purpose, so the wire format is pinned by host unit tests (host_test/hc_tlm_test.c)
 * and the network layer stays a dumb carrier.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Talker id "HC" (HybridCompass). Sentences are NMEA-shaped: '$' + body + '*'
 * + 2 hex checksum chars + CRLF, so ordinary NMEA tools can at least split them. */
#define HC_TLM_TALKER "HC"

/* Keep one push inside a single UDP datagram. */
#define HC_TLM_DATAGRAM_MAX 1200

/** Snapshot of the fused solution + solver diagnostics (filled by the caller). */
typedef struct {
    uint32_t seq;                 /* push counter                            */
    int64_t  t_us;                /* uptime, microseconds                    */

    float hdg_true_deg;           /* NAN = suppressed by the safety gates    */
    float hdg_mag_deg;
    float rot_degs;
    float roll_deg, pitch_deg;
    int   src;                    /* hc_src_t                                */
    bool  valid, fix, mag_valid, decl_set;

    float rms_cycles, dd_sigma_cycles, worst_res_cycles;
    int   nsat, ndd, nchan, n_inlier, n_outlier;
    int   n_ch_in, n_ch_snr, n_ch_pair, n_ch_geo, n_ch_elev;

    float mag_hdg_deg;            /* raw tilt-compensated compass heading    */
    float b_norm_uT, mag_temp_c;
    float gyro[3], acc[3], mag[3];
} hc_tlm_nav_t;

/** One satellite row: look angles (0x01 0x30) merged with its rawx channel. */
typedef struct {
    uint16_t sv;                  /* space-vehicle id, BDS = 200+PRN         */
    int8_t   elev;                /* deg                                     */
    int16_t  azim;                /* deg, receiver body frame                */
    uint8_t  cno;                 /* dB-Hz from 0x01 0x30                    */
    uint8_t  snr;                 /* dB-Hz from 0x02 0x57 (0 = no channel)   */
    uint8_t  lock;
    uint16_t sig;                 /* rawx signal id (0 = no channel)         */
    float    carr_frac;           /* cycles                                  */
    float    pseudrange_m_km;     /* kilometres, to keep the field short     */
} hc_tlm_sv_t;

/** Debug counters, pushed separately so the navigation line stays short. */
typedef struct {
    uint32_t rx_bytes[2], raw_epochs[2], ckerr[2], drop[2];
    uint32_t n2k_tx, n2k_err, nmea0183_tx;
    uint32_t imu_err, mag_err;
    uint32_t pps_edges[2];
    int32_t  pps_jitter_ns[2], pps_skew_ns;
    float    vin_V;
    uint32_t stack_free_words;
    int      wifi_rssi;
    int      web_clients;
    /* RF health per antenna: raw channels in the last epoch, best C/N0 from
     * 0x01 0x30, best SNR from 0x02 0x57. Appended last - see the version note. */
    uint32_t n_chan[2], best_cno[2], best_snr[2];
    /* Radio role, appended last (see the version note): 0 = off, 1 = station,
     * 2 = soft-AP; ap_sta counts the stations associated with our AP. */
    uint8_t wifi_mode;
    uint8_t ap_sta;
} hc_tlm_dbg_t;

/** Append '$HC...' sentences; returns the number of bytes written. */
int hc_tlm_build_nav(const hc_tlm_nav_t *n, char *buf, size_t cap);

/* Raw magnetometer sample sentence for calibration archives:
 * $HCMAG,seq,uptime_ms,x,y,z*CS umT]. Pushed while 'CAL REC ON' is active and
 * on demand via 'MAGSNAP'. host_test/mag_record.py appends these to a local
 * file, so one 60 s rotation can be re-fitted offline forever after. */
int hc_tlm_build_mag(uint32_t seq, int64_t t_us, const float mag[3],
                     char *buf, size_t cap);
int hc_tlm_build_dbg(const hc_tlm_dbg_t *d, char *buf, size_t cap);
/** Satellite rows, up to `per_sentence` SVs per sentence. */
int hc_tlm_build_svs(const hc_tlm_sv_t *sv, int n, int per_sentence, uint32_t seq,
                     char *buf, size_t cap);

/** NMEA XOR checksum of a sentence body (between '$' and '*'). */
uint8_t hc_tlm_checksum(const char *body);
