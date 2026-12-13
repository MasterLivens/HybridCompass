/**
 * lc29h_proto.h — Quectel LC29H(EA) NMEA 0183 / PQTM / PAIR protocol codec.
 *
 * Pure C with zero ESP-IDF dependencies so it can be unit-tested natively
 * under host_test/lc29h_proto_test.c.
 *
 * Supported sentences (Moving-Base + Rover architecture, RTCM link hardwired
 * between Base and Rover):
 *   - $PQTMTAR : Quectel Time & Attitude Report (heading, pitch, roll, baseline,
 *                accuracy, RTK quality 4=Fixed / 5=Float, used SVs)
 *   - $xxHDT   : Standard True Heading ($GNHDT / $GPHDT / $HEHDT)
 *   - $xxGGA   : Position fix, MSL/ellipsoidal altitude, fix quality, SVs, HDOP
 *   - $xxRMC   : Recommended minimum navigation data (status, lat/lon, SOG/COG)
 *   - $xxGSV   : Satellites in view (elev, azim, C/N0) for Web UI & $HCLS sky
 *   - $PQTMVERNO : Firmware version string
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hd_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LC29H_TAR_QUAL_NONE   0u
#define LC29H_TAR_QUAL_SPS    1u
#define LC29H_TAR_QUAL_DGPS   2u
#define LC29H_TAR_QUAL_PPS    3u
#define LC29H_TAR_QUAL_FIXED  4u
#define LC29H_TAR_QUAL_FLOAT  5u

typedef struct {
    uint8_t  msg_ver;
    uint32_t utc_ms;          /* ms past UTC midnight                        */
    uint8_t  quality;         /* 0=none, 4=RTK Fixed, 5=RTK Float            */
    float    baseline_m;      /* measured baseline length, m (NAN if empty)  */
    float    pitch_deg;       /* -90..+90 deg (NAN if empty)                 */
    float    roll_deg;        /* -180..+180 deg (NAN if empty)               */
    float    heading_deg;     /* 0..360 deg true north (NAN if empty)        */
    float    acc_pitch_deg;   /* 1-sigma pitch accuracy, deg (NAN if empty)  */
    float    acc_roll_deg;    /* 1-sigma roll accuracy, deg (NAN if empty)   */
    float    acc_heading_deg; /* 1-sigma heading accuracy, deg (NAN if empty)*/
    uint8_t  used_sv;
    bool     valid;           /* quality > 0 and heading_deg is finite       */
} lc29h_tar_t;

typedef struct {
    float heading_deg;        /* 0..360 deg true north                       */
    bool  valid;
} lc29h_hdt_t;

typedef struct {
    hd_pos_t pos;
    uint8_t  fix_quality;     /* 0=none, 1=SPS, 2=DGPS, 4=RTK, 5=Float RTK   */
    uint8_t  n_sats;
    float    hdop;
    bool     valid;           /* fix_quality > 0 and coordinates in range    */
} lc29h_gga_t;

typedef struct {
    uint32_t utc_ms;
    double   lat_deg;
    double   lon_deg;
    float    sog_kn;
    float    cog_deg;
    bool     valid;           /* status == 'A'                               */
} lc29h_rmc_t;

typedef struct {
    uint16_t key;             /* constellation-offset SVID (BDS=200+, GAL=300+) */
    int8_t   elev;            /* 0..90 deg                                   */
    int16_t  azim;            /* 0..359 deg                                  */
    uint8_t  cno;             /* dB-Hz (0 if not tracked)                    */
} lc29h_gsv_sat_t;

typedef struct {
    uint8_t         total_msgs;
    uint8_t         msg_num;
    uint8_t         total_sats;
    uint8_t         n_sats;
    lc29h_gsv_sat_t sat[4];
} lc29h_gsv_t;

/**
 * Verify an NMEA/PQTM/PAIR sentence (with or without leading '$', ending at
 * '*XX' plus optional CR/LF). Returns true iff checksum matches.
 */
bool lc29h_nmea_verify(const char *sentence);

/**
 * Build a framed NMEA/PQTM/PAIR command "$<body>*XX\r\n" into out[].
 * `body` must NOT contain leading '$' or trailing '*XX'.
 * Returns total length written (excluding NUL), or 0 on overflow/bad arg.
 */
size_t lc29h_build_nmea(const char *body, char *out, size_t cap);

/** Parse a verified (or unverified; checksum is checked) $PQTMTAR sentence. */
bool lc29h_parse_pqtmtar(const char *sentence, lc29h_tar_t *out);

/** Parse $GNHDT / $GPHDT / $HEHDT. */
bool lc29h_parse_hdt(const char *sentence, lc29h_hdt_t *out);

/** Parse $GNGGA / $GPGGA into hd_pos_t + fix metadata. */
bool lc29h_parse_gga(const char *sentence, lc29h_gga_t *out);

/** Parse $GNRMC / $GPRMC. */
bool lc29h_parse_rmc(const char *sentence, lc29h_rmc_t *out);

/** Parse $xxGSV (up to 4 satellites per sentence). */
bool lc29h_parse_gsv(const char *sentence, lc29h_gsv_t *out);

/** Parse $PQTMVERNO,<ver>,<date>,<time>*CS into a printable version string. */
bool lc29h_parse_verno(const char *sentence, char *ver_out, size_t cap);

/**
 * Return the list of boot-time PQTM/PAIR command bodies (without '$' / '*CS')
 * used when CONFIG_HC_LC29H_AUTO_CONFIG=y. Does not save to flash or reboot.
 */
const char *const *lc29h_init_cmd_bodies(size_t *out_count);

#ifdef __cplusplus
}
#endif
