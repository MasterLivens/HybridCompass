/**
 * hc_types.h — shared navigation types + wrap-safe angle maths.
 *
 * SPEC §5.2 rule 3: every angle lives in [0,360) and every filter operates on
 * (sin,cos) or on wrap180(a-b).  Plain float subtraction of 359.5 and 0.5 is a
 * bug, so all helpers live here and are unit-tested by hc_angles_selftest().
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HC_DEG2RAD (0.017453292519943295f)
#define HC_RAD2DEG (57.29577951308232f)
#define HC_PI      (3.14159265358979323846)
#define HC_TWO_PI  (6.28318530717958647690)

/* Carrier wavelengths used by the baseline solver, lambda = c / f with
 * c = 299792458 m/s.  These are not cosmetic: the mod-1 double-difference model
 * converts a 0.73 m baseline into phase cycles, so a wrong lambda rotates the
 * whole search.  The L5 value used to be 0.1176747 m, which is the frequency
 * 1176.45 MHz with the decimal point moved - 2.165x short, and it made every
 * L5/E5a/B2a channel fight the L1 channels for the same heading.
 *
 *   L1  1575.42 MHz : GPS L1CA / GAL E1 / QZS L1 / SBAS L1
 *   B1I 1561.098 MHz: BDS B1I  - 14.3 MHz below L1, i.e. 0.91% of wavelength,
 *                     which is 0.035 cycle on a 0.73 m baseline: small, but
 *                     twice the <0.02 cycle noise floor this design targets.
 *   L5  1176.45 MHz : GPS L5 / GAL E5a / BDS B2a / QZS L5                        */
#define HC_LAMBDA_L1  (0.1902937f)   /* 299792458 / 1575.42e6 */
#define HC_LAMBDA_B1I (0.1920395f)   /* 299792458 / 1561.098e6 (BDS B1I) */
#define HC_LAMBDA_L5  (0.2548280f)   /* 299792458 / 1176.45e6 */

/* ---------------------------------------------------------------- angle maths */
static inline float hc_wrap360f(float a)
{
    a = fmodf(a, 360.0f);
    if (a < 0.0f) {
        a += 360.0f;
    }
    return a;
}

static inline float hc_wrap180f(float a)
{
    while (a > 180.0f)  { a -= 360.0f; }
    while (a < -180.0f) { a += 360.0f; }
    return a;
}

static inline float hc_wrap_pi(float a)
{
    while (a >  (float)HC_PI)  { a -= (float)HC_TWO_PI; }
    while (a < -(float)HC_PI)  { a += (float)HC_TWO_PI; }
    return a;
}

/** Shortest signed angular distance a-b, degrees, in [-180,180). */
static inline float hc_ang_diff_deg(float a, float b)
{
    return hc_wrap180f(a - b);
}

/** Phase residual wrapped to [-0.5, 0.5) cycles. */
static inline float hc_wrap_half(float x)
{
    return x - roundf(x);
}

static inline bool hc_is_finite2(float a, float b)
{
    return isfinite(a) && isfinite(b);
}

/* ------------------------------------------------------------------- nav out */
typedef enum {
    HC_SRC_NONE = 0,      /* nothing valid -> HDT/HDM must NOT be emitted      */
    HC_SRC_GNSS,          /* validated dual-antenna carrier-phase baseline     */
    HC_SRC_MAG,           /* magnetometer (only HDM unless declination is set) */
    HC_SRC_EKF,           /* IMU dead-reckoning hold after a GNSS dropout      */
} hc_src_t;

/** Fused navigation solution consumed by NMEA0183 / NMEA2000 / Web UI. */
typedef struct {
    bool    valid;            /* any heading may be emitted at all              */
    bool    gnss_fix;         /* carrier-phase baseline validated              */
    bool    mag_valid;        /* magnetometer + calibration healthy            */
    bool    declination_set;  /* user supplied a legal magnetic variation      */
    float   heading_mag_deg;  /* 0..360, magnetic north                       */
    float   heading_true_deg; /* 0..360, TRUE north — guarded by SPEC §5.2 #1  */
    float   rot_rads;         /* yaw rate, rad/s (port = negative)             */
    float   roll_deg, pitch_deg;
    float   dd_rms_cycles;    /* baseline-solver residual, cycles              */
    float   dd_sigma_cycles;  /* zero-baseline / epoch-to-epoch phase noise    */
    uint8_t n_sv_used;
    uint8_t n_sv_tracked;
    hc_src_t src;
    int64_t t_us;             /* esp_timer timestamp of last update            */
    uint32_t seq;
} hc_nav_t;

/**
 * External dual-antenna heading measurement from an RTK-capable GNSS module
 * (e.g. Quectel LC29H(EA) Moving-Base/Rover via $PQTMTAR or $xxHDT).
 * Fed into hc_solver_ext_heading() when CONFIG_HC_GNSS_BACKEND_LC29HEA=y.
 */
typedef struct {
    bool    valid;            /* sentence parsed and heading finite            */
    bool    fixed;            /* meets fixed-heading quality gate (e.g. Q==4)  */
    uint8_t quality;          /* $PQTMTAR quality (0..5) or 4 for $xxHDT       */
    uint8_t used_sv;          /* satellites used in heading solution           */
    float   heading_deg;      /* 0..360 deg true north (raw from receiver)     */
    float   pitch_deg;        /* deg, NAN if unavailable (e.g. HDT-only)       */
    float   roll_deg;         /* deg, NAN if unavailable                       */
    float   baseline_m;       /* measured baseline length in m, NAN if unknown */
    float   acc_heading_deg;  /* 1-sigma heading accuracy, deg (NAN=unknown)   */
    float   acc_pitch_deg;    /* 1-sigma pitch accuracy, deg (NAN=unknown)     */
    int64_t stamp_us;         /* esp_timer_get_time() when received            */
    bool    from_tar;         /* true = $PQTMTAR, false = $xxHDT               */
} hc_ext_heading_t;

/** Bounded string copy. Always NUL-terminates. snprintf(dst, cap, "%s")
 *  of a longer field into a shorter one is a warning (-Wformat-truncation)
 *  and a truncated SSID or passphrase is a field-service bug, so the copy is
 *  done once, here, with the truncation visible in the caller's name. */
static inline void hc_copy_str(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0) {
        return;
    }
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

#ifdef __cplusplus
extern "C" {
#endif

/** Sanity check of the wrap helpers; returns number of failures (0 = OK). */
int hc_angles_selftest(void);

#ifdef __cplusplus
}
#endif
