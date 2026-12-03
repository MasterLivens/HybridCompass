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
    double   t_epoch;       /* exact 1 Hz epoch stamp (s) — pairing key */
    double   t_rx;          /* local hardware latch time (s)            */
    uint32_t iTOW;          /* ms, from 0x01 0x30                       */
    int64_t  stamp_us;      /* esp_timer time of arrival                */
    uint16_t nchan;
    uint16_t ngeo;
    hc_chan_obs_t chan[HC_MAX_CHAN];
    hc_geo_t      geo[HC_MAX_SV];
    /* NMEA-derived status (GGA/RMC) */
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
 * Fetch both receivers only when their epoch stamps agree (|dt| < tol_s) and
 * both are younger than age_tol_ms.  SPEC §3.3: t_epoch pairs the two boards.
 */
bool hc_gnss_pair(hc_epoch_t *e1, hc_epoch_t *e2, double *dt_epoch, int age_tol_ms);

/** Send the SPEC §3.2 enable frames (raw carrier + NAV-SVINFO). */
esp_err_t hc_gnss_enable_stream(int ant, bool enable);

/** Copy the last valid GGA sentence body (without '$'), for pass-through. */
bool hc_gnss_last_gga(int ant, char *out, size_t outcap);

/** Ask for the module firmware version (MON-VER); reply is logged by the task. */
esp_err_t hc_gnss_query_version(int ant);

#ifdef __cplusplus
}
#endif
