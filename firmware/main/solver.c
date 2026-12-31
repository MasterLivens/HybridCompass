/**
 * solver.c — baseline search + EKF.  Body frame convention used everywhere:
 *   x = bow, y = port, z = up;  heading = clockwise from North;  pitch > 0 =
 *   bow up;  roll > 0 = starboard up.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "hc_board.h"
#include "hc_cfg.h"
#include "hd_proto.h"
#include "solver.h"

static const char *TAG = "solver";

#define MAX_SAT          64          /* must cover HC_MAX_CHAN: dual-freq multi-GNSS */
/* Carrier-phase noise at 24 dB-Hz (1 Hz loop bandwidth) is still well under
 * 0.05 cycle, so a 30 dB-Hz floor only threw away usable double differences:
 * on a half-shielded balcony 37 raw channels used to collapse to 20 here. */
#define DD_MIN_SNR       24      /* dB-Hz                                    */
#define OUTLIER_CYCLES   0.20f  /* fallback mod-1 residual for "slipped / marginal".
                                 * The live threshold is noise-scaled (see
                                 * OUTLIER_SIGMA_x below); this is the floor and the
                                 * value used before any DD noise has been measured.
                                 * A fit absorbs ~0.1 cyc of a slip, so this catches
                                 * slips of 0.3 cyc and up while leaving clean data
                                 * (residuals < 0.1 cyc) alone. */
#define OUTLIER_SIGMA_X  4.0f   /* prune residuals beyond 4x the measured epoch-to-epoch
                                 * DD noise: a slip is judged against THIS rig's noise,
                                 * not against a constant guessed in a quiet lab. */
#define OUTLIER_MIN_CYC  0.06f  /* never tighter than this, or a quiet fixture prunes
                                 * ordinary multipath */
#define OUTLIER_MAX_CYC  0.30f  /* never looser than this, or a bad receiver hides a
                                 * gross slip inside "noise" */
#define OUTLIER_MAX_PASS 3      /* prune-resolve passes per epoch */
#define HC_MIN_BASELINE_M 0.10f  /* below this the baseline cannot define a heading */
#define DD_MIN_ELEV      10.0f  /* deg                                      */
#define FIX_RMS_CYCLES   0.10f  /* fix if the mod-1 residual RMS is better  */
#define FIX_RATIO        3.0f   /* and beats the next distinct minimum by 3x */
#define FIX_CONFIRM_DEG  15.0f  /* a new fix must agree with the last one, or be
                                 * reproduced by the next epoch (AR confirmation)  */
#define COARSE_STEP_DEG  3.0f
#define COARSE_H_CELLS   120    /* 360 / COARSE_STEP_DEG            */
#define COARSE_P_CELLS   11     /* 2*PITCH_WINDOW_DEG / COARSE_STEP_DEG + 1 */
#define PITCH_WINDOW_DEG 15.0f
#define REFINE_STEP_DEG  0.2f
#define MIN_SEP_DEG      20.0f  /* the next minimum must be at least this far in
                                 * heading to count as a distinct solution       */
#define MIN_SATS_FOR_FIX  4
#define MIN_DD_FOR_FIX    4      /* non-reference double differences needed. Once
                                  * the channels are split per signal this is the
                                  * bare minimum for an attitude-only fit. */
#define MAX_GRP           8      /* one group per signal: GPS-L1, B1I, L5, ...   */
#define REF_SWAP_RES_CYCLES 0.30f /* a group whose mean |residual| is worse than this
                                   * more likely has a slipped reference than that many
                                   * slipped satellites - see the reference swap below  */
#define IMU_TAU_S         1.0f  /* accel roll/pitch complementary time const */
#define IMU_HOLD_MAX_US   60000000LL /* keep gyro-integrated heading <= 60 s */
/* Stationary gyro-bias observer: a constant Z-rate offset is invisible to the
 * heading EKF over bench timescales (the 6 deg / 15 deg heading measurements
 * are too noisy to separate it from heading random walk), leaving ROT at
 * 0.4-0.6 deg/s at rest and stalling the jig's QUIET criterion for 15 s per
 * point.  A 2 s window that is genuinely still provides a trustworthy bias
 * observation; blending it slowly into the EKF state removes the offset
 * without mistaking a normal turn for bias. */
#define GYRO_STAT_WINDOW_S   2.0f
#define GYRO_STAT_STD_LIMIT  0.006f  /* rad/s (~0.34 deg/s) per-axis window std  */
#define GYRO_STAT_MEAN_LIMIT 0.06f   /* rad/s (~3.4 deg/s) |mean_z - bias| still  */
#define GYRO_STAT_ACC_TOL    1.5f    /* m/s^2 around 9.81, rejects shove/accel */
#define GYRO_STAT_BLEND      0.35f   /* per 2 s window; ~10 s to settle        */

/* Reliability gates (2026-12-31 afternoon report P0-1/P0-2) */
#define ACC_SHOCK_TOL_MPS2   1.5f    /* |acc| departures from g = shock/bump  */
#define ACC_SHOCK_HOLD_US    300000LL
#define GNSS_ACC_MAX_DEG     2.5f
#define GNSS_BL_TOL_FRAC     0.15f
#define GNSS_INNOV_GATE_DEG  5.0f    /* normal EKF update window              */
#define GNSS_INNOV_CONFIRM_DEG 3.0f  /* consecutive pending frames agreement  */
#define GNSS_CONFIRM_FRAMES  3u
#define GNSS_CONFIRM_MAX_US  1500000LL
#define MAG_NORM_MIN_FRAC    0.50f
#define MAG_NORM_MAX_FRAC    1.60f
#define MAG_INNOV_GATE_DEG   30.0f
#define MAG_SIGMA_BASE_DEG   4.0f

#define sq(x) ((x) * (x))

typedef struct {
    uint16_t key;
    uint16_t sig;
    uint16_t gid;           /* hd_sig_group(sig): the double-difference group   */
    float    lam;
    float    ex, ey, ez;    /* ENU look unit vector (receiver -> satellite) */
    float    sd;            /* single difference phase, cycles, wrapped     */
    float    w;             /* SNR weight                                   */
    uint8_t  bad;           /* flagged by the residual outlier pass, skipped in the cost */
} sat_t;

/* Channels of one signal.  A double difference is only valid INSIDE a group:
 * across signals neither the receiver clock term (which enters as f*dt, i.e.
 * 0.4 cycle per ns of clock error for the 399 MHz between L1 and L5) nor the
 * inter-signal hardware biases cancel.  Mixing signals into one double
 * difference produces phase garbage, and a 2-DOF attitude search will happily
 * fit garbage: that is what made the reported heading march through 360 deg
 * once L5 channels joined the L1 ones. */
typedef struct {
    uint16_t id;      /* hd_sig_group(sig)                 */
    float    lam;     /* wavelength of this signal         */
    int      ref;     /* index into sat[]: group reference */
    int      n;       /* members, reference included       */
} grp_t;

static hc_nav_t        s_nav;
static SemaphoreHandle_t s_nav_lock;
/* EKF state is written from THREE tasks: hc_solver_imu predicts at 100 Hz,
 * the GNSS/LC29H fix path updates at 1-10 Hz, hc_solver_mag updates when GNSS
 * is not fixing.  Unlocked interleaving of the read-modify-write sequences
 * corrupts the covariance (observed on the bench: P[1][1] diverging to 1e37,
 * P[1][0] = -inf, psi/bias NaN, heading suppressed forever).  Every EKF
 * access is under this lock; nav_publish only does an atomic float read of
 * s_psi (worst case: one tick stale). */
static SemaphoreHandle_t s_ekf_lock;
static hc_solver_diag_t s_diag;
/* Last magnetic-path refusal reason ("" = accepted). Written by mag_refuse(),
 * read by hc_solver_diag() which sits earlier in this file. */
static char s_mag_gate[64];

/* AR confirmation gate state (see hc_solver_gnss) */
static float    s_fix_hdg;      /* last accepted fix heading, deg */
static float    s_pend_hdg;     /* candidate awaiting confirmation */
static int64_t  s_pend_us;

/* EKF state: [heading (rad), gyro_z bias (rad/s)] */
static float s_psi, s_bias;
static float s_P[2][2];
static float s_psi_ok;                /* last finite EKF heading, for recovery */
static int64_t s_ekf_recover_us;
static float s_roll, s_pitch;          /* rad, measured BOARD attitude */
/* Board attitude -> vehicle (antenna baseline) attitude. The IMU sits on a board
 * that is bolted/glued at some small angle to the baseline plane; the magnetic
 * tilt compensation, the carrier-phase pitch window and the published roll/pitch
 * all belong to the vehicle frame, so they use these two accessors.
 * Small-angle addition: fine for the +-30 deg the config allows, and yaw
 * misalignment is handled by heading_offset_deg. */
static float veh_roll_rad(void)  { return s_roll  + g_cfg.mount_roll_deg  * HC_DEG2RAD; }
static float veh_pitch_rad(void) { return s_pitch + g_cfg.mount_pitch_deg * HC_DEG2RAD; }
static float s_rot_rads;
static int64_t s_last_imu_us, s_last_mag_us, s_last_gnss_us, s_last_magdiag_us;
/* stationary-window accumulation (see GYRO_STAT_* above) */
static float s_gs_t;
static float s_gs_sum[3], s_gs_sq[3];
static uint32_t s_gs_n;
/* Codex review 2026-12-04: only an accepted heading may renew IMU hold. */
static int64_t s_last_fix_us;
/* how many real samples each sensor has delivered - the gate for "no angle exists yet" (a timestamp alone cannot tell, host clocks start at 0) */
static uint32_t s_n_gnss, s_n_magdiag;
static bool  s_imu_ok, s_mag_ok, s_gnss_fix, s_ever_fixed;
/* Diagnostic only: raw tilt-compensated compass heading (deg), computed before
 * any validity gate so the bench log can show it. Never published. */
static float s_psi_mag_raw_deg = NAN;
/* Codex review 2026-12-04: calibrated magnetic angle has its own reference. */
static float s_heading_mag_deg = NAN;
static bool  s_mag_seeded;             /* first compass sample after boot */
/* reliability gate state (see constants above) */
static bool    s_acc_shock;
static int64_t s_last_shock_us;
static float   s_gnss_pend_deg;
static uint32_t s_gnss_pend_n;
static int64_t s_gnss_pend_us;
static uint32_t s_gnss_reject, s_mag_reject;
static char    s_gnss_gate[64];
static float   s_gnss_score, s_mag_score;
static float   s_gnss_innov_deg = NAN, s_mag_innov_deg = NAN;

/* Epoch-to-epoch DOUBLE-difference noise statistic (Welford).
 *
 * Keyed by (key, sig), never by key alone: a dual-frequency satellite appears
 * twice in the set and the two channels would overwrite each other.  What is
 * stored is the DOUBLE difference against that epoch's group reference, and the
 * reference itself is stored too - a delta between numbers referenced to
 * different satellites is not a double difference at all.
 *
 * The previous version differenced the SINGLE differences.  On two free-running
 * TCXO receivers that is dominated by receiver clock: the relative offset walks
 * by hundreds of cycles per second, so the statistic pinned itself to the
 * white-noise value 1/(sqrt(12)*sqrt(2)) = 0.2041 cycle and reported that as if
 * it were carrier-phase noise.  It measured the crystals, not the phase. */
static uint16_t s_prev_key[MAX_SAT], s_prev_sig[MAX_SAT];
static uint16_t s_prev_rkey[MAX_SAT], s_prev_rsig[MAX_SAT];
static float    s_prev_dd[MAX_SAT];
static bool     s_prev_valid[MAX_SAT];
static uint32_t s_ws_n;
static float    s_ws_mean, s_ws_m2;

/* --------------------------------------------------------------- publish */
static void nav_publish(void)
{
    const int64_t now = esp_timer_get_time();
    const bool imu_fresh  = s_imu_ok &&
        (now - s_last_imu_us) < (int64_t)HC_NAV_MAX_AGE_MS * 1000;
    const bool mag_fresh  = s_mag_ok && (now - s_last_mag_us) < 1000000;
    const bool gnss_fresh = (now - s_last_gnss_us) < (int64_t)HC_GNSS_MAX_AGE_MS * 1000;
    const bool gnss_ok    = s_gnss_fix && gnss_fresh && imu_fresh;
    const bool mag_ok     = mag_fresh && imu_fresh && g_cfg.declination_set;
    const bool held       = imu_fresh && s_ever_fixed &&
                            (now - s_last_fix_us) < IMU_HOLD_MAX_US;

    /* SPEC §5.2 #1 — the hard rule for emitting TRUE heading (HDT / PGN127250
     * with Reference=true): only a validated carrier-phase fix, or a legal
     * magnetic variation combined with a healthy calibrated magnetometer,
     * or a bounded IMU hold that started from a real fix. */
    const bool true_ok = gnss_ok || mag_ok || held;

    const float h_true = hc_wrap360f(s_psi * HC_RAD2DEG);

    xSemaphoreTake(s_nav_lock, portMAX_DELAY);
    s_nav.valid           = true_ok;
    s_nav.gnss_fix        = gnss_ok;
    s_nav.mag_valid       = s_mag_ok && mag_fresh && imu_fresh;
    s_nav.declination_set = g_cfg.declination_set;
    s_nav.src   = gnss_ok ? HC_SRC_GNSS : (mag_ok ? HC_SRC_MAG : (held ? HC_SRC_EKF : HC_SRC_NONE));
    s_nav.heading_true_deg = true_ok ? h_true : NAN;
    /* Codex review 2026-12-04: derive magnetic north only with known variation;
     * otherwise use the independently calibrated, fresh magnetic measurement.
     * The uncalibrated raw angle remains diagnostic-only. */
    s_nav.heading_mag_deg = true_ok && g_cfg.declination_set
                         ? hc_wrap360f(h_true - g_cfg.declination_deg)
                         : (s_nav.mag_valid ? s_heading_mag_deg : NAN);
    s_nav.rot_rads  = s_rot_rads;
    s_nav.roll_deg  = veh_roll_rad()  * HC_RAD2DEG;
    s_nav.pitch_deg = veh_pitch_rad() * HC_RAD2DEG;
    s_nav.t_us      = now;
    s_nav.seq++;
    xSemaphoreGive(s_nav_lock);
}

void hc_solver_init(void)
{
    s_nav_lock = xSemaphoreCreateMutex();
    s_ekf_lock = xSemaphoreCreateMutex();
    memset(&s_nav, 0, sizeof s_nav);
    memset(&s_diag, 0, sizeof s_diag);
    s_diag.accepted_fix_deg = NAN;   /* 0.0 would look like a real heading */
    s_diag.ext_baseline_m = NAN;
    s_diag.ext_acc_deg = NAN;        /* no external source in the raw backend */
    s_diag.ext_quality = 0;
    s_fix_hdg = NAN;                 /* the AR gate must not remember a fix this
                                      * solver never made */
    s_pend_hdg = NAN;
    s_pend_us = 0;
    for (int i = 0; i < HC_DIAG_MAX_GRP; i++) {
        s_diag.grp_res[i] = NAN;     /* same reason: no group, no residual */
    }
    s_psi_mag_raw_deg = NAN;
    s_heading_mag_deg = NAN;
    s_mag_seeded = false;
    s_acc_shock = false;
    s_last_shock_us = 0;
    s_gnss_pend_deg = NAN;
    s_gnss_pend_n = 0;
    s_gnss_pend_us = 0;
    s_gnss_reject = s_mag_reject = 0;
    s_gnss_gate[0] = '\0';
    s_gnss_score = s_mag_score = 0.0f;
    s_gnss_innov_deg = s_mag_innov_deg = NAN;
    s_psi = 0.0f;
    s_psi_ok = 0.0f;
    s_ekf_recover_us = 0;
    s_bias = 0.0f;
    s_P[0][0] = sq(1.0f * HC_DEG2RAD);   /* 1 deg initial uncertainty */
    s_P[0][1] = s_P[1][0] = 0.0f;
    /* A real MEMS gyro zero-rate offset is up to a few deg/s, not 0.01 deg/s:
     * the old prior made the EKF mathematically unable to learn it. */
    s_P[1][1] = sq(1.0f * HC_DEG2RAD);   /* 1 deg/s initial bias sigma       */
    s_roll = s_pitch = s_bias = 0.0f;
    s_rot_rads = 0.0f;
    s_gs_t = 0.0f;
    s_gs_n = 0;
    for (int i = 0; i < 3; i++) {
        s_gs_sum[i] = 0.0f;
        s_gs_sq[i] = 0.0f;
    }
    s_imu_ok = s_mag_ok = s_gnss_fix = s_ever_fixed = false;
    /* Codex review 2026-12-04: clear ages and counters on reinitialization. */
    s_last_imu_us = s_last_mag_us = s_last_gnss_us = s_last_magdiag_us = s_last_fix_us = 0;
    s_n_gnss = s_n_magdiag = 0;
    memset(s_prev_valid, 0, sizeof s_prev_valid);
    s_ws_n = 0; s_ws_mean = 0.0f; s_ws_m2 = 0.0f;
}

hc_nav_t hc_solver_nav(void)
{
    hc_nav_t out = s_nav;
    if (s_nav_lock) {
        xSemaphoreTake(s_nav_lock, portMAX_DELAY);
        out = s_nav;
        xSemaphoreGive(s_nav_lock);
    }
    return out;
}

void hc_solver_ekf_cov(float out[4])
{
    xSemaphoreTake(s_ekf_lock, portMAX_DELAY);
    out[0] = s_P[0][0]; out[1] = s_P[0][1];
    out[2] = s_P[1][0]; out[3] = s_P[1][1];
    xSemaphoreGive(s_ekf_lock);
}

hc_solver_diag_t hc_solver_diag(void)
{
    hc_solver_diag_t d = s_diag;
    const int64_t now = esp_timer_get_time();
    d.mag_heading_raw_deg = s_psi_mag_raw_deg;
    d.mag_heading_cal_deg = (s_mag_ok && g_cfg.mag_calibrated &&
                             s_last_mag_us && now >= s_last_mag_us &&
                             (now - s_last_mag_us) < 1000000LL)
                            ? s_heading_mag_deg : NAN;
    d.mag_calibrated = g_cfg.mag_calibrated;
    memcpy(d.mag_gate, s_mag_gate, sizeof d.mag_gate);
    d.gnss_score = s_gnss_score;
    d.mag_score = s_mag_score;
    d.gnss_innov_deg = s_gnss_innov_deg;
    d.mag_innov_deg = s_mag_innov_deg;
    d.acc_shock = s_acc_shock ||
                  (s_last_shock_us && now - s_last_shock_us < ACC_SHOCK_HOLD_US);
    d.imu_ok = s_imu_ok && s_last_imu_us && now >= s_last_imu_us &&
               (now - s_last_imu_us) < (int64_t)HC_NAV_MAX_AGE_MS * 1000;
    d.gnss_reject = (int)s_gnss_reject;
    d.mag_reject = (int)s_mag_reject;
    memcpy(d.gnss_gate, s_gnss_gate, sizeof d.gnss_gate);
    d.gnss_age_ms = (s_n_gnss && now >= s_last_gnss_us)
                      ? (int)((now - s_last_gnss_us) / 1000) : -1;
    d.mag_age_ms  = (s_n_magdiag && now >= s_last_magdiag_us)
                      ? (int)((now - s_last_magdiag_us) / 1000) : -1;
    d.imu_age_ms  = (s_imu_ok && s_last_imu_us && now > s_last_imu_us)
                      ? (int)((now - s_last_imu_us) / 1000) : -1;
    /* s_diag is zero-initialised, and a zero is a perfectly plausible angle.
     * Until the first real solve / magnetometer sample there is no angle to
     * report, so the debug rows must say NaN, not 0.00. */
    if (s_n_gnss == 0) {
        d.best_heading_deg = d.best_pitch_deg = d.rms_cycles = NAN;
        d.second_rms_cycles = d.second_sep_deg = NAN;
        d.worst_res_cycles  = d.dd_sigma_cycles = NAN;
    }
    if (s_n_magdiag == 0) {
        d.mag_heading_raw_deg = NAN;
    }
    return d;
}

void hc_solver_invalidate_imu(void)
{
    if (s_imu_ok) {
        ESP_LOGE("solver", "IMU chain lost (I2C error) — heading output suppressed");
    }
    s_imu_ok = false;
    nav_publish();          /* SPEC §5.2 #2: publish the invalid state at once */
}

/* ------------------------------------------------------------------- EKF */
/* SPEC 5.2 #2 for the filter itself: if the state ever becomes non-finite
 * (corrupt input that slipped past the guards, a race, or memory damage) it
 * must not latch: every later innovation compares NaN, fabsf(NaN)>10 is
 * false, and the re-alignment branch never runs again - the published
 * heading then stays NaN forever even while the sensor keeps fixing.  The
 * tripwire snaps the state back to the last finite heading and says so. */
static bool ekf_sane(void)
{
    return isfinite(s_psi) && isfinite(s_bias) &&
           isfinite(s_P[0][0]) && isfinite(s_P[0][1]) &&
           isfinite(s_P[1][0]) && isfinite(s_P[1][1]);
}

static void ekf_recover(const char *where)
{
    const int64_t now = esp_timer_get_time();
    if (now - s_ekf_recover_us > 5000000) {
        s_ekf_recover_us = now;
        ESP_LOGE(TAG, "EKF state corrupted at %s: psi=%g bias=%g P=[%g %g; %g %g] "
                 "- recovered to %.2f deg (check what fed it)",
                 where, (double)s_psi, (double)s_bias,
                 (double)s_P[0][0], (double)s_P[0][1], (double)s_P[1][0], (double)s_P[1][1],
                 (double)(s_psi_ok * HC_RAD2DEG));
    }
    s_psi  = s_psi_ok;
    s_bias = 0.0f;
    s_P[0][0] = sq(5.0f * HC_DEG2RAD);   /* loose but not silly */
    s_P[0][1] = s_P[1][0] = 0.0f;
    s_P[1][1] = sq(0.1f * HC_DEG2RAD);
}

/* Update the recovery snapshot; call only when the state is finite. */
static void ekf_snapshot(void)
{
    if (ekf_sane()) {
        s_psi_ok = s_psi;
    }
}

static void ekf_predict(float dt, float gyro_z)
{
    if (dt <= 0.0f || dt > 0.5f) {
        return;
    }
    s_psi = hc_wrap_pi(s_psi + (gyro_z - s_bias) * dt);

    const float F01 = -dt;
    const float p00 = s_P[0][0] + F01 * (s_P[1][0] + s_P[0][1]) + F01 * F01 * s_P[1][1];
    const float p01 = s_P[0][1] + F01 * s_P[1][1];
    const float p10 = s_P[1][0] + F01 * s_P[1][1];
    const float p11 = s_P[1][1];
    s_P[0][0] = p00 + 1.0e-4f * dt;    /* heading process noise  (rad^2/s) */
    s_P[0][1] = p01;
    s_P[1][0] = p10;
    s_P[1][1] = p11 + 1.0e-7f * dt;    /* gyro bias random walk            */

    if (ekf_sane()) {
        ekf_snapshot();
    } else {
        ekf_recover("predict");
    }
}

/** Scalar measurement of heading (rad, true). */
static void ekf_update_heading(float meas_rad, float r_var)
{
    const float innov = hc_wrap_pi(meas_rad - s_psi);
    const float S = s_P[0][0] + r_var;
    if (S <= 0.0f) {
        return;
    }
    const float K0 = s_P[0][0] / S;
    const float K1 = s_P[1][0] / S;
    s_psi += K0 * innov;
    s_bias += K1 * innov;
    s_psi = hc_wrap_pi(s_psi);

    const float p00 = s_P[0][0], p01 = s_P[0][1], p10 = s_P[1][0], p11 = s_P[1][1];
    /* P <- P - K*(H*P), H = [1 0] => (H*P) is the FIRST ROW of P. Using the
     * same-column diagonal (the previous code) is wrong: P11 then never
     * shrinks (process noise accumulates to 1e38) and P10 self-amplifies
     * (diverges to -inf within milliseconds once |P10| ~ r_var). Bench
     * evidence: P=[0 0; -inf 2e38] recurring exactly every update. */
    s_P[0][0] = p00 - K0 * p00;
    s_P[0][1] = p01 - K0 * p01;
    s_P[1][0] = p10 - K1 * p00;
    s_P[1][1] = p11 - K1 * p01;

    if (ekf_sane()) {
        ekf_snapshot();
    } else {
        ekf_recover("update");
    }
}

/* -------------------------------------------------- 100 Hz IMU tick */
void hc_solver_imu(const float acc[3], const float gyro[3], float dt, int64_t now_us)
{
    if (!acc || !gyro) {
        s_imu_ok = false;
        nav_publish();
        return;
    }
    /* Codex review 2026-12-04: reject every corrupt axis and invalid timestep. */
    if (!isfinite(acc[0]) || !isfinite(acc[1]) || !isfinite(acc[2]) ||
        !isfinite(gyro[0]) || !isfinite(gyro[1]) || !isfinite(gyro[2]) ||
        !isfinite(dt) || dt <= 0.0f || dt > 0.5f) {
        s_imu_ok = false;              /* SPEC §5.2 #2: NaN => fail silent  */
        nav_publish();
        return;
    }
    s_imu_ok = true;
    s_last_imu_us = now_us;

    /* complementary roll/pitch from the specific force vector */
    const float ax = acc[0], ay = acc[1], az = acc[2];
    const float rh = sqrtf(ay * ay + az * az);
    const float roll_meas  = atan2f(ay, az);
    const float pitch_meas = atan2f(-ax, (rh > 1e-3f) ? rh : 1e-3f);
    const float a = (dt > 0.0f) ? (dt / (dt + IMU_TAU_S)) : 0.0f;
    s_roll  += a * hc_wrap_pi(roll_meas - s_roll);
    s_pitch += a * hc_wrap_pi(pitch_meas - s_pitch);

    /* The board is right-handed with Z pointing up, so a POSITIVE gyro Z rate
     * is a counter-clockwise (left) turn. Heading is clockwise from north:
     * left turn => heading decreases and ROT is negative, right turn =>
     * heading increases. Negating the raw rate here keeps the EKF prediction
     * and the reported rate-of-turn on the same convention as HDT/HDM. */
    const float gz_cw = -gyro[2];

    /* Stationary window -> gyro-bias observation. The detector must not reject
     * a constant bias on X/Y (those axes often sit 2-3 deg/s off zero on this
     * MEMS); only motion VARIANCE within the window plus a bounded Z-rate
     * departure from the current bias state decide "still". Skip any window
     * that saw non-gravity acceleration; only a genuinely quiet window may pull
     * the bias state. */
    const float amag = sqrtf(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
    const bool shock_now = fabsf(amag - 9.80665f) > ACC_SHOCK_TOL_MPS2;
    if (shock_now) {
        s_last_shock_us = now_us;
    }
    s_acc_shock = shock_now ||
                  (s_last_shock_us && now_us - s_last_shock_us < ACC_SHOCK_HOLD_US);
    if (fabsf(amag - 9.80665f) > GYRO_STAT_ACC_TOL) {
        s_gs_t = 0.0f;
        s_gs_n = 0;
        for (int i = 0; i < 3; i++) {
            s_gs_sum[i] = 0.0f;
            s_gs_sq[i] = 0.0f;
        }
    } else {
        s_gs_t += dt;
        s_gs_n++;
        for (int i = 0; i < 3; i++) {
            s_gs_sum[i] += gyro[i];
            s_gs_sq[i] += gyro[i] * gyro[i];
        }
    }
    bool gyro_still = false;
    float bias_meas = 0.0f;
    if (s_gs_t >= GYRO_STAT_WINDOW_S && s_gs_n >= 20u) {
        float mean[3], std_max = 0.0f;
        const float inv_n = 1.0f / (float)s_gs_n;
        for (int i = 0; i < 3; i++) {
            mean[i] = s_gs_sum[i] * inv_n;
            float var = s_gs_sq[i] * inv_n - mean[i] * mean[i];
            if (var < 0.0f) var = 0.0f;
            const float sd = sqrtf(var);
            if (sd > std_max) std_max = sd;
        }
        const float mean_cw = -mean[2];
        if (std_max < GYRO_STAT_STD_LIMIT &&
            fabsf(mean_cw - s_bias) < GYRO_STAT_MEAN_LIMIT) {
            gyro_still = true;
            bias_meas = mean_cw;    /* same cw convention as gz_cw */
        }
        s_gs_t = 0.0f;
        s_gs_n = 0;
        for (int i = 0; i < 3; i++) {
            s_gs_sum[i] = 0.0f;
            s_gs_sq[i] = 0.0f;
        }
    }

    xSemaphoreTake(s_ekf_lock, portMAX_DELAY);
    if (gyro_still && isfinite(bias_meas)) {
        s_bias += GYRO_STAT_BLEND * (bias_meas - s_bias);
    }
    s_rot_rads = gz_cw - s_bias;
    ekf_predict(dt, gz_cw);
    xSemaphoreGive(s_ekf_lock);
    nav_publish();
}

/* ------------------------------------------------------- magnetometer tick */
/* Rate-limited explanation of why the magnetic path is being refused.  Without
 * this the only symptom is "src=NONE", which costs an hour of bench time. */
static int64_t s_mag_warn_us;
static void mag_refuse(const char *why)
{
    /* Store for the web/log diagnostic lines regardless of rate limiting:
     * the log line is throttled, but "why is the compass needle dead right
     * now" must always have a current answer. */
    snprintf(s_mag_gate, sizeof s_mag_gate, "%s", why);
    const int64_t now = esp_timer_get_time();
    if (now - s_mag_warn_us < 10000000) {      /* at most one per 10 s */
        return;
    }
    s_mag_warn_us = now;
    ESP_LOGW(TAG, "magnetometer refused: %s", why);
}

void hc_solver_mag(const float mag[3], int64_t now_us)
{
    /* Diagnostic-only: the raw tilt-compensated compass reading, computed before
     * any gate, so the bench log can answer "what does the magnetometer think the
     * heading is?" even while the fusion path is (correctly) refusing it.
     * Never used for output - see s_mag_ok / nav_publish(). */
    if (mag && isfinite(mag[0]) && isfinite(mag[1]) && isfinite(mag[2])) {
        s_last_magdiag_us = now_us; s_n_magdiag++;   /* freshness of the *sample*, independent of
                                       * whether the output path accepts it */
        const float rp = veh_pitch_rad(), rr = veh_roll_rad();
        const float cp = cosf(rp), sp = sinf(rp);
        const float cr = cosf(rr),  sr = sinf(rr);
        const float Hx = mag[0] * cp + mag[1] * sr * sp + mag[2] * cr * sp;
        const float Hy = mag[1] * cr - mag[2] * sr;
        /* Rotate out the module's mounting yaw: the compass measures in the
         * module's own frame, the reference direction is the baseline. */
        s_psi_mag_raw_deg = hc_wrap360f((atan2f(Hy, Hx) - g_cfg.mag_yaw_deg * HC_DEG2RAD)
                                        * HC_RAD2DEG);
    } else {
        s_psi_mag_raw_deg = NAN;
    }

    if (!mag || !isfinite(mag[0]) || !isfinite(mag[1]) || !isfinite(mag[2])) {
        s_mag_ok = false;
        mag_refuse("stale/invalid I2C read");
        return;
    }
    if (!g_cfg.mag_calibrated) {
        /* Uncalibrated magnetometer => no use.  Say so loudly (rate limited): this
         * is the single most common reason the heading source stays NONE on the
         * bench, and the fix is a BOOT-key long press. */
        mag_refuse("NOT CALIBRATED - long-press BOOT to start the 3-D calibration, "
                   "rotate through all attitudes, long-press again to store");
        s_mag_ok = false;
        return;
    }

    float c[3];
    float d[3];
    for (int i = 0; i < 3; i++) {
        d[i] = mag[i] - g_cfg.mag_offset[i];
    }
    if (g_cfg.mag_mat_set) {
        for (int i = 0; i < 3; i++) {
            c[i] = g_cfg.mag_mat[i][0] * d[0] +
                   g_cfg.mag_mat[i][1] * d[1] +
                   g_cfg.mag_mat[i][2] * d[2];
        }
    } else {
        for (int i = 0; i < 3; i++) {
            c[i] = d[i] * g_cfg.mag_scale[i];
        }
    }
    const float norm = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    const float nom = g_cfg.mag_field_nominal_uT > 5.0f ? g_cfg.mag_field_nominal_uT : 45.0f;
    const float norm_ratio = norm / nom;
    if (norm_ratio < MAG_NORM_MIN_FRAC || norm_ratio > MAG_NORM_MAX_FRAC) {
        char why[192];
        snprintf(why, sizeof why,
                 "|B|=%.1f (%.2fx nominal %.1f) outside %.2f..%.2f: interference or bad cal",
                 (double)norm, (double)norm_ratio, (double)nom,
                 (double)MAG_NORM_MIN_FRAC, (double)MAG_NORM_MAX_FRAC);
        mag_refuse(why);
        s_mag_ok = false;              /* hard-iron disturbance / bad sensor  */
        s_mag_score = 0.0f;
        return;
    }
    s_mag_ok = true;
    s_mag_gate[0] = '\0';
    s_last_mag_us = now_us;
    float mag_score = 100.0f - fabsf(norm_ratio - 1.0f) * 100.0f;
    if (mag_score < 0.0f) mag_score = 0.0f;
    if (mag_score > 100.0f) mag_score = 100.0f;

    /* tilt compensation into the horizontal plane */
    const float rp = veh_pitch_rad(), rr = veh_roll_rad();
    const float cp = cosf(rp), sp = sinf(rp);
    const float cr = cosf(rr),  sr = sinf(rr);
    const float Hx = c[0] * cp + c[1] * sr * sp + c[2] * cr * sp;   /* forward */
    const float Hy = c[1] * cr - c[2] * sr;                          /* port    */
    float psi_mag = atan2f(Hy, Hx) - g_cfg.mag_yaw_deg * HC_DEG2RAD;   /* magnetic heading,
                                                                       * reference frame */
    psi_mag = hc_wrap_pi(psi_mag);
    s_heading_mag_deg = hc_wrap360f(psi_mag * HC_RAD2DEG); /* Codex review 2026-12-04 */

    if (!g_cfg.declination_set) {
        /* SPEC §5.2 #1: without a legal variation the EKF state stays in the
         * TRUE frame, so a magnetic measurement cannot be fused. It is still
         * exported as $GPHDM by nav_out. */
        nav_publish();
        return;
    }
    const float psi_true = hc_wrap_pi(psi_mag + g_cfg.declination_deg * HC_DEG2RAD);

    /* Only help the filter when the carrier-phase solution is not fixing;
     * otherwise the 1-2 cm baseline beats a magnetometer by an order of
     * magnitude and would only inject local interference.  The measurement
     * sigma is now adaptive (4 deg at full score instead of the old fixed
     * 15 deg) so the EKF follows the compass at normal/high turn rates; a
     * shock or a large gyro/mag innovation pauses only the fusion, not the
     * diagnostic angle. */
    if (!s_gnss_fix) {
        xSemaphoreTake(s_ekf_lock, portMAX_DELAY);
        const float psi_true_deg = hc_wrap360f(psi_true * HC_RAD2DEG);
        const float pred_deg = hc_wrap360f(s_psi * HC_RAD2DEG);
        const float innov_deg = hc_wrap180f(psi_true_deg - pred_deg);
        s_mag_innov_deg = innov_deg;
        const bool seed = (!s_mag_seeded && !s_ever_fixed);
        bool apply = true;
        if (seed) {
            /* First real compass sample after boot: seed the EKF directly. */
            s_psi = psi_true;
            s_mag_seeded = true;
        } else if (s_acc_shock) {
            apply = false;
            s_mag_score = 30.0f;
            s_mag_reject++;
            mag_refuse("accel shock - magnetic fusion paused");
        } else if (fabsf(innov_deg) > MAG_INNOV_GATE_DEG) {
            apply = false;
            s_mag_score = mag_score * 0.2f;
            s_mag_reject++;
            char why[96];
            snprintf(why, sizeof why, "mag/gyro innovation %+.1f deg > %.0f: update skipped",
                     (double)innov_deg, (double)MAG_INNOV_GATE_DEG);
            mag_refuse(why);
        }
        if (apply) {
            float sig_deg = MAG_SIGMA_BASE_DEG *
                            (100.0f / (mag_score > 25.0f ? mag_score : 25.0f));
            if (sig_deg < 3.0f) sig_deg = 3.0f;
            if (fabsf(innov_deg) > 5.0f) {
                sig_deg += 0.1f * fabsf(innov_deg);
            }
            if (sig_deg > 15.0f) sig_deg = 15.0f;
            s_mag_score = mag_score;
            s_mag_gate[0] = '\0';
            if (!seed) {
                ekf_update_heading(psi_true, sq(sig_deg * HC_DEG2RAD));
            }
        }
        xSemaphoreGive(s_ekf_lock);
    } else {
        s_mag_score = mag_score;
        s_mag_innov_deg = NAN;
    }
    nav_publish();
}

/* ---------------------------------------------------- baseline evaluation */
static void baseline_vec(float head_rad, float pitch_rad, float roll_rad,
                         float *bx, float *by, float *bz)
{
    const float sh = sinf(head_rad), ch = cosf(head_rad);
    const float sp = sinf(pitch_rad), cp = cosf(pitch_rad);
    /* Codex review 2026-12-05: the baseline is the body X axis. Rotation
     * about that axis (roll) cannot change its ENU direction. */
    (void)roll_rad;
    *bx = sh * cp;                     /* East */
    *by = ch * cp;                     /* North */
    *bz = sp;                          /* Up */
}

/* Split the usable channels into double-differencing groups, one per signal.
 * The reference of a group is its strongest channel, so that the reference's own
 * phase noise enters a single double difference instead of all of them. A group
 * with fewer than two channels cannot produce a double difference and is
 * dropped: a lone channel is a phase measurement with nothing to compare it to,
 * and letting the search fit it is how a wrong attitude buys an extra minimum. */
static int group_sats(const sat_t *sv, int n, grp_t *g)
{
    int ng = 0;
    for (int i = 0; i < n; i++) {
        if (sv[i].bad) {
            continue;
        }
        int k = -1;
        for (int j = 0; j < ng; j++) {
            if (g[j].id == sv[i].gid) {
                k = j;
                break;
            }
        }
        if (k < 0) {
            if (ng >= MAX_GRP) {
                continue;
            }
            k = ng++;
            g[k].id  = sv[i].gid;
            g[k].lam = sv[i].lam;
            g[k].ref = i;
            g[k].n   = 0;
        }
        g[k].n++;
        if (sv[i].w > sv[g[k].ref].w) {
            g[k].ref = i;
        }
    }
    int keep = 0;
    for (int j = 0; j < ng; j++) {
        if (g[j].n >= 2) {
            g[keep++] = g[j];
        }
    }
    return keep;
}

/* Double differences actually available = sum over groups of (members - 1). */
static int count_dd(const grp_t *g, int ng)
{
    int ndd = 0;
    for (int j = 0; j < ng; j++) {
        ndd += g[j].n - 1;
    }
    return ndd;
}

/* Sum of the weights that contribute a residual: the denominator of a weighted
 * RMS. Not the number of double differences - see eval_cost(). */
static float weight_sum(const sat_t *sv, int n, const grp_t *g, int ng)
{
    float wsum = 0.0f;
    for (int i = 0; i < n; i++) {
        if (sv[i].bad) {
            continue;
        }
        for (int j = 0; j < ng; j++) {
            if (g[j].id == sv[i].gid && g[j].ref != i) {
                wsum += sv[i].w;
                break;
            }
        }
    }
    return wsum;
}

/* Weighted sum of squared mod-1 double-difference residuals, one double
 * difference per channel against its own GROUP reference (never a global one:
 * see grp_t). *out_wsum gets the sum of the weights that contributed a residual.
 *
 * That sum matters. The cost is sum(w*r*r) with w in [0.2, 1.0], and the old code
 * divided it by the number of double differences, so the reported residual RMS
 * came out sqrt(w) too small - a factor of 2.2 at SNR 30 dB-Hz. A wrong minimum
 * then passed the 0.1 cycle fix gate, the outlier pass pruned the satellites
 * that disagreed with it, and the survivors fitted an even wronger answer. The
 * weighted RMS is sqrt(sum(w*r*r)/sum(w)), which is the same formula for the
 * best and the second candidate, so the 3x ratio gate compares like with like.
 *
 * When res != NULL the per-channel residual (cycles, wrapped to +-0.5) is written
 * out too - that is what the outlier pass needs. */
static float eval_cost(const sat_t *sv, int n, const grp_t *g, int ng,
                       float head_rad, float pitch_rad, float roll_rad,
                       int *out_evals, float *res, float *out_wsum)
{
    float bx, by, bz;
    baseline_vec(head_rad, pitch_rad, roll_rad, &bx, &by, &bz);

    float scale[MAX_GRP], pref[MAX_GRP], sdref[MAX_GRP];
    for (int j = 0; j < ng; j++) {
        const sat_t *r = &sv[g[j].ref];
        scale[j] = g_cfg.baseline_m / g[j].lam;
        pref[j]  = scale[j] * (bx * r->ex + by * r->ey + bz * r->ez);
        sdref[j] = r->sd;
    }

    float cost = 0.0f, wsum = 0.0f;
    for (int i = 0; i < n; i++) {
        if (sv[i].bad) {
            continue;
        }
        int j = -1;
        for (int k = 0; k < ng; k++) {
            if (g[k].id == sv[i].gid && g[k].ref != i) {
                j = k;
                break;
            }
        }
        if (j < 0) {
            continue;              /* a reference channel carries no residual */
        }
        const float pred = scale[j] * (bx * sv[i].ex + by * sv[i].ey + bz * sv[i].ez)
                           - pref[j];
        const float dd = hc_wrap_half(sv[i].sd - sdref[j]);
        const float r  = hc_wrap_half(dd - pred);
        if (res) {
            res[i] = r;
        }
        cost += sv[i].w * r * r;
        wsum += sv[i].w;
    }
    if (out_wsum) {
        *out_wsum = wsum;
    }
    if (out_evals) {
        (*out_evals)++;
    }
    return cost;
}

/* Cost of a single group at a fixed attitude.  Handing eval_cost() a one-element
 * group array makes it skip every other channel, which is exactly the question
 * "is this group's reference the problem, or is the group's data the problem?" */
static float one_group_cost(const sat_t *sv, int n, const grp_t *g,
                            float h, float p, float r)
{
    return eval_cost(sv, n, g, 1, h, p, r, NULL, NULL, NULL);
}

/* Full mod-1 search of (heading, pitch) with |b| = L from the config.  Wrapped in
 * a function because the whole search is repeated after the outlier pass.
 *
 * Pass 1: coarse grid, 3 deg in heading and 3 deg in pitch inside the IMU window.
 *         The ENTIRE grid is kept, because the second minimum has to be read out
 *         of the same grid the winner came from.  The old code scored the
 *         alternative on a 15 deg ladder at the winner's pitch only, while the
 *         winner had been through a 2D grid and a 0.2 deg refinement: that
 *         systematically inflated rms2/rms, which is exactly the number the 3x
 *         fix gate trusts, and it hid wrong solutions as "well separated".
 * Pass 2: best stored cell outside a +-20 deg heading exclusion around the winner
 *         - no extra cost evaluations.
 * Pass 3+4: refine BOTH candidates to 0.2 deg, so the ratio compares like with
 *         like.  ~2500 evaluations per pass, i.e. ~1 MFLOP/s at 1 Hz: noise-free. */
static void search_best(sat_t *sv, int n, const grp_t *g, int ng,
                        float imu_pitch_rad, float roll_rad,
                        float *best_cost, float *best_h, float *best_p,
                        float *second_cost, float *second_h, int *evals)
{
#define N_H_CELL COARSE_H_CELLS
#define N_P_CELL COARSE_P_CELLS
    static float grid[N_P_CELL][N_H_CELL];   /* 5 kB, only ever touched by the
                                              * solver task, so static is safe */

    const float p0 = imu_pitch_rad * HC_RAD2DEG - PITCH_WINDOW_DEG;
    /* A wrong cell count here would silently drop part of the sky from the
     * search, so tie the integer cell counts to the float step sizes. */
    _Static_assert(COARSE_H_CELLS == (int)(360.0f / COARSE_STEP_DEG + 0.5f),
                   "COARSE_H_CELLS does not match COARSE_STEP_DEG");
    _Static_assert(COARSE_P_CELLS == (int)(2.0f * PITCH_WINDOW_DEG / COARSE_STEP_DEG) + 1,
                   "COARSE_P_CELLS does not match PITCH_WINDOW_DEG/COARSE_STEP_DEG");
    float bc = 1e30f, bp = 0.0f, bh = 0.0f;
    int bi = 0, bj = 0;

    for (int ip = 0; ip < N_P_CELL; ip++) {
        const float pitch = (p0 + ip * COARSE_STEP_DEG) * HC_DEG2RAD;
        for (int ih = 0; ih < N_H_CELL; ih++) {
            const float h = ih * COARSE_STEP_DEG * HC_DEG2RAD;
            const float c = eval_cost(sv, n, g, ng, h, pitch, roll_rad, evals, NULL, NULL);
            grid[ip][ih] = c;
            if (c < bc) {
                bc = c; bi = ip; bj = ih;
            }
        }
    }
    bh = bj * COARSE_STEP_DEG * HC_DEG2RAD;
    bp = (p0 + bi * COARSE_STEP_DEG) * HC_DEG2RAD;

    float sc = 1e30f;
    int si = -1, sj = -1;
    for (int ip = 0; ip < N_P_CELL; ip++) {
        for (int ih = 0; ih < N_H_CELL; ih++) {
            const float hdeg = ih * COARSE_STEP_DEG;
            if (fabsf(hc_wrap180f(hdeg - bh * HC_RAD2DEG)) < MIN_SEP_DEG) {
                continue;
            }
            if (grid[ip][ih] < sc) {
                sc = grid[ip][ih]; si = ip; sj = ih;
            }
        }
    }
    if (si < 0) {
        sc = 1e30f;                      /* no competitor at all: not a fix, and
                                          * the caller's DD count gate stops it */
    }
    float sh = (sj >= 0) ? sj * COARSE_STEP_DEG * HC_DEG2RAD : 0.0f;
    float sp = (si >= 0) ? (p0 + si * COARSE_STEP_DEG) * HC_DEG2RAD : 0.0f;

    /* Codex review 2026-12-05: keep both refinement grids centred on their
     * coarse candidates. Updating the grid centre as costs improved let the
     * search walk outside the IMU window (bench: +/-26 deg for a +/-15 window).
     * Give winner and competitor identical refinement spans and pitch bounds. */
    const float bh0 = bh, bp0 = bp, sh0 = sh, sp0 = sp;
    const float pmin = p0 * HC_DEG2RAD;
    const float pmax = (p0 + 2.0f * PITCH_WINDOW_DEG) * HC_DEG2RAD;
    for (int dp = -10; dp <= 10; dp++) {
        const float pitch = bp0 + dp * REFINE_STEP_DEG * HC_DEG2RAD;
        if (pitch < pmin || pitch > pmax) { continue; }
        for (int dh = -15; dh <= 15; dh++) {
            const float h = hc_wrap_pi(bh0 + dh * REFINE_STEP_DEG * HC_DEG2RAD);
            const float c = eval_cost(sv, n, g, ng, h, pitch, roll_rad, evals, NULL, NULL);
            if (c < bc) {
                bc = c; bh = hc_wrap_pi(h); bp = pitch;
            }
        }
    }

    for (int dp = -10; dp <= 10 && si >= 0; dp++) {
        const float pitch = sp0 + dp * REFINE_STEP_DEG * HC_DEG2RAD;
        if (pitch < pmin || pitch > pmax) { continue; }
        for (int dh = -15; dh <= 15; dh++) {
            const float h = hc_wrap_pi(sh0 + dh * REFINE_STEP_DEG * HC_DEG2RAD);
            if (fabsf(hc_wrap180f(h * HC_RAD2DEG - bh * HC_RAD2DEG)) < MIN_SEP_DEG) {
                continue;                /* must stay a distinct solution */
            }
            const float c = eval_cost(sv, n, g, ng, h, pitch, roll_rad, evals, NULL, NULL);
            if (c < sc) {
                sc = c; sh = hc_wrap_pi(h);
            }
        }
    }

    *best_cost = bc;
    *best_h = bh;
    *best_p = bp;
    *second_cost = sc;
    *second_h = sh;
#undef N_H_CELL
#undef N_P_CELL
}

/* ---------------------------------------------------- main 1 Hz solve */
void hc_solver_gnss(const hc_epoch_t *e1, const hc_epoch_t *e2, float dt_epoch)
{
    (void)dt_epoch;
    sat_t sat[MAX_SAT];
    grp_t grp[MAX_GRP];
    memset(sat, 0, sizeof sat);   /* sat[].bad must start clean: garbage there
                                   * silently deletes channels from the search */
    memset(grp, 0, sizeof grp);
    int n = 0;
    /* Where the channels get lost, printed in the status line: raw channels ->
     * SNR/lock ok -> paired on the other receiver -> has a 0x01 0x30 look angle ->
     * above the elevation mask. Without this a low "nsat" is guesswork. */
    int st_snr = 0, st_pair = 0, st_geo = 0, st_elev = 0;
    const int st_in = e1->nchan;

    /* Which channel of receiver 2 belongs to each channel of receiver 1.  One pure
     * function (hd_chan_pair) decides it, keyed on hd_sv_key(sv,sig); the same
     * function feeds the pairing counters, so the number the log prints is the
     * number the solver actually uses.  An inline "svid equal AND sig equal" loop
     * counted pairing separately from solving and could not say WHY a satellite was
     * missing - which matters, because a satellite the two receivers number
     * differently is otherwise indistinguishable from a satellite one of them lost. */
    static hd_chan_id_t id1[HC_MAX_CHAN], id2[HC_MAX_CHAN];
    static int map12[HC_MAX_CHAN];
    for (int i = 0; i < e1->nchan; i++) {
        id1[i].key = e1->chan[i].key;
        id1[i].sv  = e1->chan[i].sv;
        id1[i].sig = e1->chan[i].sig;
        id1[i].snr = (int8_t)e1->chan[i].snr;
    }
    for (int j = 0; j < e2->nchan; j++) {
        id2[j].key = e2->chan[j].key;
        id2[j].sv  = e2->chan[j].sv;
        id2[j].sig = e2->chan[j].sig;
        id2[j].snr = (int8_t)e2->chan[j].snr;
    }
    hd_chan_match_t cm;
    hd_chan_pair(id1, e1->nchan, id2, e2->nchan, map12, &cm);
    s_diag.n_chan_paired = cm.n_matched;
    s_diag.n_only_a  = cm.only_a;
    s_diag.n_only_b  = cm.only_b;
    s_diag.sv_min_a  = cm.sv_min_a;
    s_diag.sv_max_a  = cm.sv_max_a;
    s_diag.sv_min_b  = cm.sv_min_b;
    s_diag.sv_max_b  = cm.sv_max_b;
    s_diag.n_dup_a   = cm.dup_a;
    s_diag.n_dup_b   = cm.dup_b;

    for (int i = 0; i < e1->nchan && n < MAX_SAT; i++) {
        const hc_chan_obs_t *a = &e1->chan[i];
        if (a->snr < DD_MIN_SNR || a->lock == 0) {
            continue;
        }
        st_snr++;
        /* matching channel on the second receiver */
        const int j2 = map12[i];
        const hc_chan_obs_t *b = (j2 >= 0) ? &e2->chan[j2] : NULL;
        if (!b || b->snr < DD_MIN_SNR || b->lock == 0) {
            continue;
        }
        st_pair++;
        /* look vector from 0x01 0x30 (SPEC §3.4 — no ephemeris needed) */
        const hc_geo_t *g = NULL;
        for (int j = 0; j < e1->ngeo; j++) {
            if (e1->geo[j].key == a->key) {
                g = &e1->geo[j];
                break;
            }
        }
        if (!g) {
            for (int j = 0; j < e2->ngeo; j++) {  /* the peer's sky table counts too */
                if (e2->geo[j].key == a->key) {
                    g = &e2->geo[j];
                    break;
                }
            }
        }
        if (!g) {
            continue;
        }
        st_geo++;
        if (g->elev < DD_MIN_ELEV) {
            continue;
        }
        st_elev++;
        const float el = (float)g->elev * HC_DEG2RAD;
        const float az = (float)g->azim * HC_DEG2RAD;
        if (!isfinite(el) || !isfinite(az)) {
            continue;
        }
        sat[n].key = a->key;
        sat[n].bad = 0;
        sat[n].sig = a->sig;
        sat[n].gid = hd_sig_group(a->sig);
        sat[n].lam = hd_sig_wavelength(a->sig);
        sat[n].ex = cosf(el) * sinf(az);
        sat[n].ey = cosf(el) * cosf(az);
        sat[n].ez = sinf(el);
        sat[n].sd = hc_wrap_half(a->carr_frac - b->carr_frac);
        const float snr = (a->snr < b->snr) ? a->snr : b->snr;
        float w = (snr - 25.0f) / 20.0f;
        if (w < 0.2f) { w = 0.2f; }
        if (w > 1.0f) { w = 1.0f; }
        sat[n].w = w;
        n++;
    }

    /* ---- signal groups, then the epoch-to-epoch DOUBLE-difference noise ----
     * Grouping happens first because both the noise statistic and the search need
     * it. Inside one group, against that group's own reference, the receiver clock
     * term cancels and the geometric part of a static short baseline moves by far
     * less than 0.001 cycle per second, so what is left is phase noise:
     * sigma_dd = stdev(delta) / sqrt(2), the same convention as before.
     *
     * The old statistic differenced the SINGLE differences. Two free-running TCXO
     * receivers drift against each other by hundreds of cycles per second, so it
     * always landed on the uniform-white-noise value 1/(sqrt(12)*sqrt(2)) = 0.2041
     * cycle and was reported as if it were the carrier-phase noise (it was 0.2058
     * on the bench). That number said nothing about the observations, and it made
     * the "DD noise" acceptance metric of SPEC §11 unmeasurable. */
    int ngrp = group_sats(sat, n, grp);
    s_diag.n_grp = ngrp;
    for (int j = 0; j < ngrp; j++) {
        const int r = grp[j].ref;
        s_diag.grp_id[j]  = grp[j].id;
        s_diag.grp_n[j]   = grp[j].n;
        s_diag.grp_res[j] = NAN;
        for (int i = 0; i < n; i++) {
            if (i == r || sat[i].bad || sat[i].gid != grp[j].id) {
                continue;
            }
            const float dd = hc_wrap_half(sat[i].sd - sat[r].sd);
            int slot = -1;
            for (int k = 0; k < MAX_SAT; k++) {
                if (s_prev_valid[k] && s_prev_key[k] == sat[i].key
                                    && s_prev_sig[k] == sat[i].sig) {
                    slot = k;      /* (key, sig): a dual-frequency satellite must
                                    * not let its L1 slot be overwritten by its L5 */
                    break;
                }
            }
            if (slot >= 0 && s_prev_rkey[slot] == sat[r].key
                          && s_prev_rsig[slot] == sat[r].sig) {
                /* only comparable when the group reference stayed the same: a
                 * delta between double differences on different references is not
                 * a double difference */
                const float d = hc_wrap_half(dd - s_prev_dd[slot]);
                s_ws_n++;
                const float dlt = d - s_ws_mean;
                s_ws_mean += dlt / (float)s_ws_n;
                s_ws_m2 += dlt * (d - s_ws_mean);
            }
            if (slot < 0) {
                for (int k = 0; k < MAX_SAT; k++) {
                    if (!s_prev_valid[k]) {
                        slot = k;
                        break;
                    }
                }
                if (slot < 0) {
                    slot = 0;
                }
                s_prev_valid[slot] = true;
                s_prev_key[slot] = sat[i].key;
                s_prev_sig[slot] = sat[i].sig;
            }
            s_prev_dd[slot]    = dd;
            s_prev_rkey[slot]  = sat[r].key;
            s_prev_rsig[slot]  = sat[r].sig;
        }
    }
    if (s_ws_n > 3) {
        const float var = s_ws_m2 / (float)(s_ws_n - 1);
        s_diag.dd_sigma_cycles = sqrtf(var / 2.0f);
        s_diag.dd_sigma_n = s_ws_n;
        if (s_ws_n > 2000) {          /* slide the window a little */
            /* Codex review 2026-12-04: preserve variance when aging the count. */
            s_ws_m2 *= 999.0f / (float)(s_ws_n - 1);
            s_ws_n = 1000;
        }
    }

    s_diag.n_sat = n;
    s_diag.n_chan_in = st_in;
    s_diag.n_snr_ok  = st_snr;
    s_diag.n_pair_ok = st_pair;
    s_diag.n_geo_ok  = st_geo;
    s_diag.n_elev_ok = st_elev;
    s_nav.n_sv_tracked = (uint8_t)(e1->nchan > 255 ? 255 : e1->nchan);

    if (n < MIN_SATS_FOR_FIX || g_cfg.baseline_m <= 0.05f) {
        s_gnss_fix = false;
        s_diag.fix = false;
        s_diag.rms_cycles = 9.99f;
        static int64_t last_warn_us;
        const int64_t now = esp_timer_get_time();
        if (now - last_warn_us > 10000000) {
            last_warn_us = now;
            ESP_LOGW(TAG, "only %d usable satellites (need %d) or baseline %.3f m — "
                          "no carrier-phase fix", n, MIN_SATS_FOR_FIX,
                          (double)g_cfg.baseline_m);
        }
        xSemaphoreTake(s_nav_lock, portMAX_DELAY);
        s_nav.gnss_fix = false;
        s_nav.n_sv_used = (uint8_t)n;
        xSemaphoreGive(s_nav_lock);
        nav_publish();
        return;
    }

    /* How much of the sky can actually be double-differenced.  Splitting per
     * signal costs degrees of freedom - 14 channels spread over 3 signals give
     * 11 double differences, not 13 - and that is the honest count: the two that
     * disappeared were never measurements, they were clock junk. */
    const int ndd_avail = count_dd(grp, ngrp);
    if (ndd_avail < MIN_DD_FOR_FIX) {
        s_gnss_fix = false;
        s_diag.fix = false;
        s_diag.rms_cycles = 9.99f;
        s_diag.n_dd = ndd_avail;
        static int64_t last_ndd_warn;
        const int64_t now = esp_timer_get_time();
        if (now - last_ndd_warn > 10000000) {
            last_ndd_warn = now;
            ESP_LOGW(TAG, "only %d double differences inside the signal groups (need %d): "
                          "%d group(s), sizes %d/%d/%d - no carrier-phase fix",
                     ndd_avail, MIN_DD_FOR_FIX, ngrp,
                     ngrp > 0 ? grp[0].n : 0, ngrp > 1 ? grp[1].n : 0,
                     ngrp > 2 ? grp[2].n : 0);
        }
        xSemaphoreTake(s_nav_lock, portMAX_DELAY);
        s_nav.gnss_fix = false;
        s_nav.n_sv_used = (uint8_t)n;
        xSemaphoreGive(s_nav_lock);
        nav_publish();
        return;
    }

    int evals = 0;
    float best_cost, best_h, best_p, second_cost, second_h;
    search_best(sat, n, grp, ngrp, veh_pitch_rad(), veh_roll_rad(),
                &best_cost, &best_h, &best_p, &second_cost, &second_h, &evals);

    /* Residual outlier rejection.  One slipped or marginal channel is enough to
     * wreck both the residual and the discrimination ratio, and with two
     * free-running receivers slips are routine.  Mark the channels whose mod-1
     * residual at the best minimum stays beyond OUTLIER_CYCLES and search again
     * without them - but never give up more than a third of the set, otherwise
     * the "clean" solution is just the leftovers of a bad one.
     *
     * The residuals are computed unconditionally now.  They are also what
     * identifies a poisoned group reference (below) and what the per-group
     * diagnostic prints, and hiding them behind the rms0 gate meant the one case
     * they would have explained was the one case they were not available for. */
    float res[MAX_SAT];
    int   nbad = 0, nrefchg = 0;
    for (int i = 0; i < n; i++) {
        res[i] = NAN;                 /* NAN = this channel carries no double
                                       * difference (it is a group reference, or
                                       * its group has too few members) */
    }
    eval_cost(sat, n, grp, ngrp, best_h, best_p, veh_roll_rad(), NULL, res, NULL);

    /* A slipped REFERENCE star shifts every double difference of its group by the
     * same amount, which looks like "the whole group is bad" instead of "one bad
     * channel".  Try the other channels of that group as the reference, and keep
     * the change only if the group's fit improves by a wide margin - otherwise this
     * is just another knob for fitting noise. */
    for (int j = 0; j < ngrp; j++) {
        float sum = 0.0f;
        int   cnt = 0;
        for (int i = 0; i < n; i++) {
            if (sat[i].gid == grp[j].id && isfinite(res[i])) {
                sum += fabsf(res[i]);
                cnt++;
            }
        }
        if (cnt < 2 || grp[j].n < 3 || (sum / (float)cnt) < REF_SWAP_RES_CYCLES) {
            continue;
        }
        const float c0 = one_group_cost(sat, n, &grp[j], best_h, best_p, veh_roll_rad());
        grp_t bestg = grp[j];
        float cbest = c0;
        for (int c = 0; c < n; c++) {
            if (sat[c].bad || sat[c].gid != grp[j].id || c == grp[j].ref) {
                continue;
            }
            grp_t t = grp[j];
            t.ref = c;
            const float cc = one_group_cost(sat, n, &t, best_h, best_p, veh_roll_rad());
            if (cc < cbest) {
                cbest = cc;
                bestg = t;
            }
        }
        if (bestg.ref != grp[j].ref && cbest < 0.25f * c0) {
            ESP_LOGW(TAG, "%s: every channel of the group is %.3f cyc off at the best "
                          "minimum - reference star %u looks slipped, switching the "
                          "group reference to %u", hd_sig_name(grp[j].id),
                     (double)(sum / (float)cnt), sat[grp[j].ref].key, sat[bestg.ref].key);
            grp[j] = bestg;
            nrefchg++;
        }
    }

    /* Re-search once if the reference of a group moved. */
    if (nrefchg > 0) {
        ngrp = group_sats(sat, n, grp);
        s_diag.n_grp = ngrp;
        search_best(sat, n, grp, ngrp, veh_pitch_rad(), veh_roll_rad(),
                    &best_cost, &best_h, &best_p, &second_cost, &second_h, &evals);
        for (int i = 0; i < n; i++) {
            res[i] = NAN;
        }
        eval_cost(sat, n, grp, ngrp, best_h, best_p, veh_roll_rad(), NULL, res, NULL);
    }

    /* Prune one channel at a time, resolving in between, against a threshold that
     * is THIS rig's noise rather than a constant: 4x the measured epoch-to-epoch DD
     * sigma, floored and capped so that a quiet bench does not prune ordinary
     * multipath and a noisy one does not hide a gross slip inside "noise".
     *
     * The one-shot version of this pass missed single slips: least squares happily
     * moves the attitude towards a 0.34 cycle slip, which spreads the error over
     * every channel (the bench run put the heading 3.8 deg off with a worst
     * residual of only 0.13 cyc), so "is anything over 0.2 cyc?" answers no.  After
     * dropping the single worst channel the compromise collapses, the slip stands
     * out, and the next pass removes it.
     *
     * Pruning only happens around a minimum that is already plausible (rms below
     * the fix threshold).  At a WRONG minimum the mod-1 residuals are spread over
     * +-0.5 cycle, so "big residual" would flag half of perfectly good channels and
     * the survivors would happily fit an even wronger answer.  And never give up
     * more than a third of the set, for the same reason. */
    float thr = OUTLIER_CYCLES;
    if (s_diag.dd_sigma_n > 3 && isfinite(s_diag.dd_sigma_cycles)) {
        thr = OUTLIER_SIGMA_X * s_diag.dd_sigma_cycles;
        if (thr < OUTLIER_MIN_CYC) { thr = OUTLIER_MIN_CYC; }
        if (thr > OUTLIER_MAX_CYC) { thr = OUTLIER_MAX_CYC; }
    }
    bool pruned = false;
    for (int pass = 0; pass < OUTLIER_MAX_PASS; pass++) {
        const float wsum_p = weight_sum(sat, n, grp, ngrp);
        if (sqrtf(best_cost / (wsum_p > 0.0f ? wsum_p : 1.0f)) >= FIX_RMS_CYCLES) {
            break;                       /* the fit itself is not believable: the
                                          * residuals are not telling us anything */
        }
        int worst_i = -1;
        float worst_v = 0.0f;
        for (int i = 0; i < n; i++) {
            if (isfinite(res[i]) && fabsf(res[i]) > worst_v) {
                worst_v = fabsf(res[i]);
                worst_i = i;
            }
        }
        if (worst_i < 0 || worst_v <= thr) {
            break;
        }
        if ((nbad + 1) * 3 > n || (n - nbad - 1) < MIN_SATS_FOR_FIX) {
            break;
        }
        ESP_LOGI(TAG, "residual %.3f cyc on %s ch %u exceeds %.3f cyc (%.1fx the measured "
                      "DD noise): dropping it and solving again (%d/%d pruned)",
                 (double)worst_v, hd_sig_name(sat[worst_i].sig), sat[worst_i].key,
                 (double)thr, (double)OUTLIER_SIGMA_X, nbad + 1, OUTLIER_MAX_PASS);
        sat[worst_i].bad = 1;
        nbad++;
        pruned = true;
        ngrp = group_sats(sat, n, grp);   /* group sizes and references shift */
        s_diag.n_grp = ngrp;
        search_best(sat, n, grp, ngrp, veh_pitch_rad(), veh_roll_rad(),
                    &best_cost, &best_h, &best_p, &second_cost, &second_h, &evals);
        for (int i = 0; i < n; i++) {
            res[i] = NAN;
        }
        eval_cost(sat, n, grp, ngrp, best_h, best_p, veh_roll_rad(), NULL, res, NULL);
    }
    if (!pruned) {
        nbad = 0;          /* nothing survived the test: keep the full set and its verdict */
    }
    const int nen = n - nbad;

    const int   ndd    = count_dd(grp, ngrp);
    const float wsum_f = weight_sum(sat, n, grp, ngrp);
    const float rms  = sqrtf(best_cost  / (wsum_f > 0.0f ? wsum_f : 1.0f));
    const float rms2 = sqrtf(second_cost / (wsum_f > 0.0f ? wsum_f : 1.0f));

    bool fix = (rms < FIX_RMS_CYCLES) && (rms2 > FIX_RATIO * rms)
               && (ndd >= MIN_DD_FOR_FIX);

    /* AR confirmation gate.  A single lucky epoch must not be allowed to jump the
     * heading by a hundred degrees: on a noisy bench the second-best minimum
     * sometimes sits only 2x away, and one epoch passing the 3x test is not proof.
     * A fix that disagrees with the last accepted one must be reproduced by a later
     * epoch.  (The state lives at file scope, not as function-local statics, so that
     * hc_solver_init() can clear it: a re-initialised solver must not be judged
     * against a fix it has forgotten - and the host tests depend on that too.) */
    if (fix) {
        const float cand = hc_wrap360f(best_h * HC_RAD2DEG);
        const bool cont  = isfinite(s_fix_hdg) &&
                           fabsf(hc_wrap180f(cand - s_fix_hdg)) <= FIX_CONFIRM_DEG;
        const bool conf  = isfinite(s_pend_hdg) &&
                           (esp_timer_get_time() - s_pend_us) < 5000000 &&
                           fabsf(hc_wrap180f(cand - s_pend_hdg)) <= FIX_CONFIRM_DEG;
        if (!cont && !conf) {
            fix = false;                          /* not believed yet          */
            s_pend_hdg = cand;
            s_pend_us  = esp_timer_get_time();
            static int64_t last_pend_log;
            if (esp_timer_get_time() - last_pend_log > 10000000) {
                last_pend_log = esp_timer_get_time();
                if (isfinite(s_fix_hdg)) {
                    ESP_LOGW(TAG, "AR candidate %.1f deg passes the 3x test but disagrees with the "
                                  "last accepted fix (%.1f deg): awaiting the next epoch to confirm",
                             (double)cand, (double)s_fix_hdg);
                } else {
                    ESP_LOGW(TAG, "AR candidate %.1f deg is the first to pass the 3x test: "
                                  "awaiting one more epoch (within 5 s) to confirm it",
                             (double)cand);
                }
            }
        } else {
            s_pend_hdg = NAN;
            s_fix_hdg  = cand;
            s_diag.accepted_fix_deg = cand;
        }
    }
    /* A failed epoch does NOT void the pending candidate: on a noisy bench only a
     * fraction of epochs pass the 3x test at all.  The candidate simply expires by
     * age (5 s), so what is required is two passing epochs that agree, not two
     * consecutive ones. */

    s_diag.best_heading_deg = hc_wrap360f(best_h * HC_RAD2DEG);
    s_diag.best_pitch_deg = best_p * HC_RAD2DEG;
    s_diag.rms_cycles = rms;
    s_diag.second_rms_cycles = rms2;
    s_diag.second_sep_deg = fabsf(hc_wrap180f(second_h * HC_RAD2DEG - best_h * HC_RAD2DEG));
    s_diag.n_dd = ndd;
    {   /* Worst mod-1 residual at the accepted minimum: separates a cycle slip
         * from plain noise, which the RMS alone hides.  Plus the mean residual of
         * each signal group, which is what says WHICH signal is limiting the fix -
         * without it "rms 0.15" is one number for the whole sky and you cannot see
         * that only the L5 group is bad. */
        float worst = 0.0f;
        for (int i = 0; i < n; i++) {
            if (isfinite(res[i]) && fabsf(res[i]) > worst) {
                worst = fabsf(res[i]);
            }
        }
        s_diag.worst_res_cycles = worst;
        for (int j = 0; j < ngrp; j++) {
            float sum = 0.0f;
            int   cnt = 0;
            for (int i = 0; i < n; i++) {
                if (sat[i].gid == grp[j].id && isfinite(res[i])) {
                    sum += fabsf(res[i]);
                    cnt++;
                }
            }
            s_diag.grp_res[j] = (cnt > 0) ? sum / (float)cnt : NAN;
        }
        static int64_t last_grp_log;
        const int64_t now = esp_timer_get_time();
        if (now - last_grp_log > 10000000) {
            last_grp_log = now;
            char txt[180];
            int  off = 0;
            for (int j = 0; j < ngrp && off < (int)sizeof txt - 40; j++) {
                off += snprintf(&txt[off], sizeof txt - (size_t)off, " | %s x%d  %.3f cyc",
                                hd_sig_name(grp[j].id), grp[j].n,
                                (double)s_diag.grp_res[j]);
            }
            txt[off] = '\0';
            ESP_LOGI(TAG, "DD groups (%d):%s", ngrp, txt);
            ESP_LOGI(TAG, "sigma_dd %.4f cyc over %u deltas | ndd %d of %d channels | "
                          "weighted %.1f | rms %.4f 2nd %.4f",
                     (double)s_diag.dd_sigma_cycles, (unsigned)s_diag.dd_sigma_n,
                     ndd, nen, (double)wsum_f, (double)rms, (double)rms2);
            /* Where the channels went. A satellite the two receivers number
             * differently and a satellite one receiver lost both shrink the fix set,
             * and nothing else on this bench distinguishes them: the sv ranges of
             * the unmatched channels do. Two disjoint ranges (1..13 against
             * 201..207) means the key mapping is wrong; an empty range on one side
             * means that receiver simply is not tracking it. */
            ESP_LOGI(TAG, "channel pairing: %d matched by key+signal | %d only in a1"
                          " (sv %d..%d) | %d only in a2 (sv %d..%d) | duplicates %d/%d"
                          " | no look angle: %d",
                     s_diag.n_chan_paired, s_diag.n_only_a, s_diag.sv_min_a,
                     s_diag.sv_max_a, s_diag.n_only_b, s_diag.sv_min_b, s_diag.sv_max_b,
                     s_diag.n_dup_a, s_diag.n_dup_b, s_diag.n_noeph);
        }
    }
    s_diag.n_inlier = nen;
    s_diag.n_outlier = nbad;
    s_diag.n_eval = evals;
    s_diag.fix = fix;

    float heading = s_diag.best_heading_deg;
#if CONFIG_HC_BASELINE_ALIGN_STERN_AFT
    /* baseline A(aft) -> B(bow) already points at the bow */
#else
    heading = hc_wrap360f(heading + 180.0f);
#endif
    heading = hc_wrap360f(heading + g_cfg.heading_offset_deg);

    s_last_gnss_us = esp_timer_get_time(); s_n_gnss++;
    const bool was_fix = s_gnss_fix;

    /* A baseline below ~10 cm cannot define a heading: the phase centres are
     * close enough that every attitude looks the same and the mod-1 search has
     * no magnitude constraint.  The lab zero-baseline jig is exactly that case -n     * it is there to measure DD noise (SPEC §11), not to navigate.  The fix
     * statistics are still published, only the heading source is refused. */
    const bool bl_ok = (g_cfg.baseline_m >= HC_MIN_BASELINE_M);
    static bool warned_short_baseline;
    if (fix && !bl_ok && !warned_short_baseline) {
        warned_short_baseline = true;
        ESP_LOGW(TAG, "carrier-phase fix valid but baseline is only %.3f m - "
                      "heading NOT published (a <%.2f m baseline cannot define a heading). "
                      "Set CONFIG_HC_BASELINE_MM / NVS 'bl' to the real phase-centre separation.",
                 (double)g_cfg.baseline_m, (double)HC_MIN_BASELINE_M);
    }
    s_gnss_fix = fix && bl_ok;
    if (s_gnss_fix) {
        s_ever_fixed = true;
        s_last_fix_us = s_last_gnss_us; /* Codex review 2026-12-04 */
    }

    static bool logged_state;
    if (fix != logged_state) {
        logged_state = fix;
        ESP_LOGI(TAG, "baseline %s: heading %7.2f deg  pitch %6.2f deg  rms %.4f cyc "
                      "(%d sats, %d DD; 2nd minimum %.4f cyc @ %.0f deg)",
                 fix ? "FIXED" : "FLOAT", (double)heading, (double)s_diag.best_pitch_deg,
                 (double)rms, n, ndd, (double)rms2, (double)s_diag.second_sep_deg);
    }

    if (fix) {
        /* Carrier phase knows the BASELINE pitch; the IMU knows the BOARD pitch.
         * Their difference is the installation misalignment - on a bench where the
         * 9-axis module is only "roughly level" this is exactly the number that
         * belongs in CONFIG_HC_MOUNT_PITCH_TENTHS (or NVS 'mpoff'). */
        const float dpitch = s_diag.best_pitch_deg - s_pitch * HC_RAD2DEG;
        static int64_t last_mis_log;
        if (fabsf(dpitch) > 2.0f && esp_timer_get_time() - last_mis_log > 30000000) {
            last_mis_log = esp_timer_get_time();
            ESP_LOGW(TAG, "board/baseline misalignment: phase pitch %+.1f deg vs IMU board pitch "
                          "%+.1f deg => set CONFIG_HC_MOUNT_PITCH_TENTHS=%d (NVS 'mpoff'=%+.1f)",
                     (double)s_diag.best_pitch_deg, (double)(s_pitch * HC_RAD2DEG),
                     (int)lroundf(dpitch * 10.0f), (double)dpitch);
            /* A tilt error theta shows up in a tilt-compensated compass as roughly
             * theta * tan(inclination); near Wuhan the inclination is +58 deg, so
             * tan = 1.6 - tens of degrees of heading error from tens of degrees of
             * tilt is expected, and it is not a sensor defect. */
            ESP_LOGW(TAG, "a %+.1f deg board tilt buys about %.1f deg of magnetic heading error "
                          "(tan inclination ~1.6 at Wuhan) - level the module or set the mount "
                          "offset before trusting MAGHDG", (double)dpitch, (double)(fabsf(dpitch) * 1.6f));
        }
    }

    if (s_gnss_fix) { /* Codex review 2026-12-04: do not fuse rejected short baselines. */
        /* Measurement noise scales with the residual: with L metres of baseline
         * a 0.01 cycle DD residual is ~0.25 deg on a 0.5 m baseline. */
        float sig_deg = 20.0f * rms;
        if (sig_deg < 0.15f) { sig_deg = 0.15f; }
        if (sig_deg > 15.0f) { sig_deg = 15.0f; }
        xSemaphoreTake(s_ekf_lock, portMAX_DELAY);
        const float meas = heading * HC_DEG2RAD;
        const float innov = hc_wrap180f(heading - hc_wrap360f(s_psi * HC_RAD2DEG));

        if (fabsf(innov) > 10.0f || !was_fix) {
            /* A validated carrier-phase fix is accurate to a fraction of a
             * degree, so a >10 deg disagreement means the FILTER is wrong
             * (cold start, long hold, or the 15 deg step test rig of SPEC M3).
             * Align instead of winding in over tens of seconds. */
            const float prev_hdg = hc_wrap360f(s_psi * HC_RAD2DEG);
            s_psi = hc_wrap_pi(meas);
            s_P[0][0] = sq(sig_deg * HC_DEG2RAD);
            s_P[0][1] = s_P[1][0] = 0.0f;
            if (fabsf(innov) > 10.0f) {
                ESP_LOGW(TAG, "EKF re-aligned to carrier-phase fix: %+.1f deg step "
                              "(was %.2f, now %.2f)", (double)innov,
                         (double)prev_hdg, (double)heading);
            }
        } else {
            ekf_update_heading(meas, sq(sig_deg * HC_DEG2RAD));
        }
        xSemaphoreGive(s_ekf_lock);
    }

    xSemaphoreTake(s_nav_lock, portMAX_DELAY);
    s_nav.gnss_fix = fix;
    s_nav.n_sv_used = (uint8_t)n;
    s_nav.dd_rms_cycles = rms;
    s_nav.dd_sigma_cycles = s_diag.dd_sigma_cycles;
    xSemaphoreGive(s_nav_lock);

    nav_publish();
}

/* ------------------------------------------- external RTK heading (LC29H) */
void hc_solver_ext_heading(const hc_ext_heading_t *h)
{
    if (!h) {
        return;
    }
    const int64_t now = (h->stamp_us > 0) ? h->stamp_us : esp_timer_get_time();
    const bool valid = h->valid && isfinite(h->heading_deg);
    const bool module_fix = valid && h->fixed;
    const bool imu_fresh = s_imu_ok && s_last_imu_us &&
                           (now - s_last_imu_us) < (int64_t)HC_NAV_MAX_AGE_MS * 1000;
    const bool acc_ok = isfinite(h->acc_heading_deg) &&
                        h->acc_heading_deg <= GNSS_ACC_MAX_DEG;
    bool bl_ok = false;
    if (isfinite(h->baseline_m) && g_cfg.baseline_m > 0.05f) {
        bl_ok = fabsf(h->baseline_m - g_cfg.baseline_m) <=
                GNSS_BL_TOL_FRAC * g_cfg.baseline_m;
    } else if (!isfinite(h->baseline_m) && !h->from_tar) {
        bl_ok = true;                  /* $xxHDT fallback carries no baseline */
    }
    const bool fix_ok = module_fix && bl_ok && acc_ok && imu_fresh && !s_acc_shock;

    /* Reliability score (diagnostic): module fix + accuracy + baseline + IMU. */
    float score = 0.0f;
    if (module_fix) score += 40.0f;
    if (acc_ok) {
        score += 20.0f;
    } else if (isfinite(h->acc_heading_deg) && h->acc_heading_deg < 10.0f) {
        score += 20.0f * (10.0f - h->acc_heading_deg) / (10.0f - GNSS_ACC_MAX_DEG);
    }
    if (bl_ok) score += 20.0f;
    if (imu_fresh && !s_acc_shock) score += 20.0f;
    if (score < 0.0f) score = 0.0f;
    if (score > 100.0f) score = 100.0f;
    s_gnss_score = score;

    s_diag.best_heading_deg  = valid ? hc_wrap360f(h->heading_deg) : NAN;
    s_diag.best_pitch_deg    = isfinite(h->pitch_deg) ? h->pitch_deg : NAN;
    s_diag.rms_cycles        = NAN;
    s_diag.second_rms_cycles = NAN;
    s_diag.second_sep_deg    = NAN;
    s_diag.worst_res_cycles  = NAN;
    s_diag.n_sat             = (int)h->used_sv;
    s_diag.n_dd              = 0;
    s_diag.n_inlier          = (int)h->used_sv;
    s_diag.n_outlier         = 0;
    s_diag.n_eval            = 0;
    s_diag.ext_quality       = (int)h->quality;
    s_diag.ext_baseline_m    = isfinite(h->baseline_m) ? h->baseline_m : NAN;
    s_diag.ext_acc_deg       = isfinite(h->acc_heading_deg) ? h->acc_heading_deg : NAN;
    s_diag.gnss_fixed        = fix_ok;
    s_diag.gnss_acc_ok       = acc_ok;
    s_diag.gnss_bl_ok        = bl_ok;
    s_diag.acc_shock         = s_acc_shock;
    s_diag.imu_ok            = imu_fresh;

    s_last_gnss_us = now;
    s_n_gnss++;
    const bool was_fix = s_gnss_fix;
    bool accepted = false;

    if (!fix_ok) {
        s_gnss_fix = false;
        s_gnss_pend_n = 0;
        if (!module_fix) {
            snprintf(s_gnss_gate, sizeof s_gnss_gate,
                     "module not Fixed (qual=%u valid=%d)", (unsigned)h->quality,
                     valid ? 1 : 0);
        } else if (!bl_ok) {
            snprintf(s_gnss_gate, sizeof s_gnss_gate,
                     "baseline %.3f m vs cfg %.3f m (>%.0f%%)",
                     (double)h->baseline_m, (double)g_cfg.baseline_m,
                     (double)(GNSS_BL_TOL_FRAC * 100.0f));
        } else if (!acc_ok) {
            snprintf(s_gnss_gate, sizeof s_gnss_gate,
                     "acc %.2f deg > %.1f deg",
                     isfinite(h->acc_heading_deg) ? (double)h->acc_heading_deg : -1.0,
                     (double)GNSS_ACC_MAX_DEG);
        } else if (s_acc_shock) {
            snprintf(s_gnss_gate, sizeof s_gnss_gate, "accel shock");
        } else {
            snprintf(s_gnss_gate, sizeof s_gnss_gate, "IMU stale");
        }
        s_gnss_innov_deg = NAN;
    } else {
        float heading = hc_wrap360f(h->heading_deg);
#if !CONFIG_HC_BASELINE_ALIGN_STERN_AFT
        heading = hc_wrap360f(heading + 180.0f);
#endif
        heading = hc_wrap360f(heading + g_cfg.heading_offset_deg);

        xSemaphoreTake(s_ekf_lock, portMAX_DELAY);
        if (!isfinite(heading)) {
            mag_refuse("heading measurement non-finite (config?)");
            snprintf(s_gnss_gate, sizeof s_gnss_gate, "heading non-finite");
        } else {
            float sig_deg = isfinite(h->acc_heading_deg) ? h->acc_heading_deg : 0.5f;
            if (sig_deg < 0.15f) sig_deg = 0.15f;
            if (sig_deg > 3.0f) sig_deg = 3.0f;
            const float meas = heading * HC_DEG2RAD;
            const float cur_deg = hc_wrap360f(s_psi * HC_RAD2DEG);
            const float innov = hc_wrap180f(heading - cur_deg);
            s_gnss_innov_deg = innov;
            const float abs_innov = fabsf(innov);

            if (abs_innov <= GNSS_INNOV_GATE_DEG) {
                ekf_update_heading(meas, sq(sig_deg * HC_DEG2RAD));
                s_gnss_pend_n = 0;
                s_gnss_gate[0] = '\0';
                accepted = true;
            } else {
                /* Do not let a single outlier/bogus Fixed frame snap the EKF:
                 * require GNSS_CONFIRM_FRAMES consistent frames close together. */
                const bool same_pending =
                    s_gnss_pend_n > 0 &&
                    now >= s_gnss_pend_us &&
                    (now - s_gnss_pend_us) <= GNSS_CONFIRM_MAX_US &&
                    fabsf(hc_wrap180f(heading - s_gnss_pend_deg)) <=
                        GNSS_INNOV_CONFIRM_DEG;
                if (same_pending) {
                    s_gnss_pend_n++;
                } else {
                    s_gnss_pend_deg = heading;
                    s_gnss_pend_n = 1;
                }
                s_gnss_pend_us = now;
                if (s_gnss_pend_n >= GNSS_CONFIRM_FRAMES) {
                    const float prev_hdg = cur_deg;
                    s_psi = hc_wrap_pi(meas);
                    s_P[0][0] = sq(sig_deg * HC_DEG2RAD);
                    s_P[0][1] = s_P[1][0] = 0.0f;
                    s_gnss_pend_n = 0;
                    s_gnss_gate[0] = '\0';
                    accepted = true;
                    ESP_LOGW(TAG, "EKF realigned to LC29H fix after %u frames: %+.1f deg "
                                  "(was %.2f, now %.2f)",
                             (unsigned)GNSS_CONFIRM_FRAMES, (double)innov,
                             (double)prev_hdg, (double)heading);
                } else {
                    s_gnss_reject++;
                    snprintf(s_gnss_gate, sizeof s_gnss_gate,
                             "innovation %+.1f deg > %.1f (pending %u/%u)",
                             (double)innov, (double)GNSS_INNOV_GATE_DEG,
                             (unsigned)s_gnss_pend_n, (unsigned)GNSS_CONFIRM_FRAMES);
                }
            }
        }
        xSemaphoreGive(s_ekf_lock);

        if (accepted) {
            s_ever_fixed = true;
            s_last_fix_us = now;
            s_gnss_fix = true;
            s_diag.accepted_fix_deg = s_diag.best_heading_deg;
        } else {
            s_gnss_fix = was_fix;
        }
    }
    s_diag.fix = s_gnss_fix;

    static bool ext_logged_state;
    if (s_gnss_fix != ext_logged_state) {
        ext_logged_state = s_gnss_fix;
        ESP_LOGI(TAG, "LC29H heading %s: raw %.2f deg pitch %.2f deg qual=%u sv=%u "
                      "bl=%.3f m acc=%.2f deg score=%.0f%s%s",
                 s_gnss_fix ? "FIXED" : "UNFIXED",
                 (double)s_diag.best_heading_deg, (double)s_diag.best_pitch_deg,
                 (unsigned)h->quality, (unsigned)h->used_sv,
                 (double)h->baseline_m, (double)h->acc_heading_deg, (double)score,
                 s_gnss_gate[0] ? " gate=" : "", s_gnss_gate);
    }

    xSemaphoreTake(s_nav_lock, portMAX_DELAY);
    s_nav.gnss_fix        = s_gnss_fix;
    s_nav.n_sv_used       = h->used_sv;
    s_nav.n_sv_tracked    = h->used_sv;
    s_nav.dd_rms_cycles   = NAN;
    s_nav.dd_sigma_cycles = NAN;
    xSemaphoreGive(s_nav_lock);

    nav_publish();
}
