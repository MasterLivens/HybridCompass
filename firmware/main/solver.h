/**
 * solver.h — dual-antenna carrier-phase baseline solver + 9-axis EKF hold.
 *
 * Pipeline (SPEC §5.1 task_heading_solver):
 *   1. pair the two receivers on identical t_epoch        (gnss_rx.c)
 *   2. single-difference the fractional carrier phases of the common satellites
 *      (kills both receiver clock/phase offsets)
 *   3. double-difference against the strongest satellite  (kills the ambiguity
 *      common-mode term; the remaining integer ambiguity is resolved by the
 *      baseline-length constrained mod-1 search)
 *   4. grid + refine search of (heading, pitch) with |b| = L from the config,
 *      using the L1/L5 wavelength per channel and the (elev, azim) look vectors
 *      from 0x01 0x30 (no broadcast ephemeris needed — SPEC §3.4)
 *   5. validation: RMS residual + separation from the next distinct minimum
 *   6. EKF(heading, gyro bias) blends the RTK-quality heading with the IMU
 *      gyro integration and, when legal, the tilt-compensated magnetometer.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gnss_rx.h"
#include "hc_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HC_DIAG_MAX_GRP 8   /* one double-difference group per signal */

typedef struct {
    /* last solver iteration diagnostics */
    float   best_heading_deg;
    float   best_pitch_deg;
    float   rms_cycles;
    float   second_rms_cycles;
    float   second_sep_deg;
    int     n_sat;
    int     n_dd;
    /* channel funnel: raw channels -> SNR/lock ok -> paired on the peer receiver
     * -> has a look angle (0x01 0x30) -> above the elevation mask */
    int     n_chan_in, n_snr_ok, n_pair_ok, n_geo_ok, n_elev_ok;
    int     n_chan_paired;  /* channels matched between the receivers by satellite
                             * key + signal (hd_chan_pair), before any SNR gate */
    int     n_only_a, n_only_b;      /* keys seen by one receiver only          */
    int     sv_min_a, sv_max_a;      /* sv range of a1's unmatched channels     */
    int     sv_min_b, sv_max_b;      /* ... and of a2's: two disjoint ranges is
                                     * the signature of a numbering-convention
                                     * mismatch, not of a lost satellite         */
    int     n_dup_a, n_dup_b;        /* same key twice inside one block         */
    int     n_noeph;        /* paired channels with no 0x01 0x30 look angle: they
                             * cannot be pointed at, so they cannot be used */
    /* channels kept after the residual outlier pass, and how many were dropped */
    int     n_inlier, n_outlier;
    /* Signal groups (hd_sig_group): how many the sky split into, how many
     * channels each carries, and each group's mean |mod-1 residual| at the
     * accepted minimum. This is the evidence for "what limits the fix": a group
     * whose residuals are far worse than the others is the one to look at - its
     * own RF chain, its inter-signal bias, or a slip on its reference star. */
    int      n_grp;
    int      grp_n[HC_DIAG_MAX_GRP];
    uint16_t grp_id[HC_DIAG_MAX_GRP];
    float    grp_res[HC_DIAG_MAX_GRP];
    float   worst_res_cycles;   /* worst mod-1 residual at the accepted minimum */
    float   accepted_fix_deg;   /* last fix that passed AR + confirmation (NAN = none) */
    int     n_eval;
    bool    fix;
    /* raw tilt-compensated compass heading, diagnostics only (NAN = no data) */
    float   mag_heading_raw_deg;
    /* calibrated tilt-compensated magnetic heading (magnetic north, NAN when
     * not calibrated / refused / stale) - the blue Web needle uses this so
     * its angular rate matches the physical turn once hard/soft iron is removed */
    float   mag_heading_cal_deg;
    bool    mag_calibrated;
    /* zero-baseline / epoch-to-epoch double-difference phase noise */
    float   dd_sigma_cycles;
    uint32_t dd_sigma_n;
    /* age of the most recent sample from each sensor, in ms; -1 = never saw one.
     * Debug pages and the log line print these next to the angle they belong to:
     * an angle from a sensor that stopped talking is worse than no angle. */
    int     gnss_age_ms, mag_age_ms, imu_age_ms;
    /* Moving-baseline detail of an EXTERNAL heading source (LC29H backend):
     * module-declared RTK quality (4=Fixed, 5=Float, 0=invalid), the measured
     * baseline length (must agree with the configured antenna spacing - it is
     * the cheapest proof the dual-antenna link is real) and the module's own
     * heading accuracy estimate. NAN / quality 0 on the RAW_SOLVER backend. */
    float   ext_baseline_m, ext_acc_deg;
    int     ext_quality;
    /* Why the magnetic path refused its last measurement ("NOT CALIBRATED",
     * "|B|=... outside ...", ...).  Empty string = last measurement ACCEPTED.
     * Without this the only symptom on screen is a missing needle. */
    char    mag_gate[64];
    /* Reliability gates (2026-12-31 afternoon report): GNSS and magnetometer
     * scores, last innovations, shock/IMU health, reject counters and gate text.
     * Page/debug tools use these to explain why a source is trusted or not. */
    float   gnss_score, mag_score;       /* 0..100                              */
    float   gnss_innov_deg;              /* GNSS - EKF prediction, deg (NAN=no) */
    float   mag_innov_deg;               /* mag  - EKF prediction, deg (NAN=no) */
    bool    gnss_fixed;                  /* qual=4 and passed bl/acc/IMU gates  */
    bool    gnss_acc_ok;
    bool    gnss_bl_ok;
    bool    acc_shock;                   /* |acc| departure / recent bump       */
    bool    imu_ok;                      /* IMU fresh                           */
    int     gnss_reject, mag_reject;     /* frames skipped by reliability gates */
    char    gnss_gate[64];               /* reason when GNSS frame rejected     */
} hc_solver_diag_t;

void hc_solver_init(void);

/** 100 Hz: complementary roll/pitch + EKF prediction. */
void hc_solver_imu(const float acc[3], const float gyro[3], float dt, int64_t now_us);

/** Tilt-compensated magnetic heading measurement (may be rejected). */
void hc_solver_mag(const float mag[3], int64_t now_us);

/** 1 Hz: full baseline solve on a paired epoch set (RAW_SOLVER backend). */
void hc_solver_gnss(const hc_epoch_t *e1, const hc_epoch_t *e2, float dt_epoch);

/** External RTK heading input (e.g. Quectel LC29H(EA) $PQTMTAR / $xxHDT). */
void hc_solver_ext_heading(const hc_ext_heading_t *h);

/** Thread-safe copy of the published solution. */
hc_nav_t hc_solver_nav(void);
hc_solver_diag_t hc_solver_diag(void);
/* Row-major EKF covariance [P00 P01; P10 P11] (rad^2 / rad^2/s).
 * Diagnostics + host tests: an unstable update shows up here long before
 * the published heading visibly breaks. */
void hc_solver_ekf_cov(float out[4]);

/** Set by app_main when the IMU chain goes stale (SPEC §5.2 #2). */
void hc_solver_invalidate_imu(void);

#ifdef __cplusplus
}
#endif
