/* Host-side validation of the baseline solver (no ESP runtime needed). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_rx.h"
#include "hc_cfg.h"
#include "hc_types.h"
#include "hd_proto.h"
#include "solver.h"

hc_cfg_t g_cfg;
static long long g_now = 1000000;
int64_t esp_timer_get_time(void) { return g_now; }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static unsigned rnd_state = 12345u;
static double urand(void)          /* uniform [-1,1] */
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return ((double)((rnd_state >> 8) & 0xFFFF) / 32768.0) - 1.0;
}

/* independent copy of the model, to generate ground truth */
static void model_baseline(double h_deg, double p_deg, double r_deg, double *bx, double *by, double *bz)
{
    /* Codex review 2026-12-05: spherical ENU direction of the body X axis. */
    const double h = h_deg * HC_DEG2RAD, p = p_deg * HC_DEG2RAD;
    (void)r_deg;
    *bx = sin(h) * cos(p);
    *by = cos(h) * cos(p);
    *bz = sin(p);
}

static void build_epochs(double heading_deg, double pitch_deg, double noise_cyc,
                         int nsat, hc_epoch_t *e1, hc_epoch_t *e2)
{
    memset(e1, 0, sizeof *e1);
    memset(e2, 0, sizeof *e2);

    double bx, by, bz;
    model_baseline(heading_deg, pitch_deg, 0.0, &bx, &by, &bz);

    e1->have_raw = e2->have_raw = true;
    e1->t_epoch = e2->t_epoch = 302400.0;
    e1->nchan = e2->nchan = (uint16_t)nsat;
    e1->ngeo = (uint16_t)nsat;

    for (int i = 0; i < nsat; i++) {
        const double el = 15.0 + 70.0 * (double)i / (double)(nsat - 1 > 0 ? nsat - 1 : 1);
        const double az = fmod(23.0 * i + 7.0 * i * i, 360.0);
        const uint16_t sig = (i % 3 == 0) ? 0x0402 : 0x0002;      /* 1/3 on L5 */
        const double lam = (sig == 0x0402) ? HC_LAMBDA_L5 : HC_LAMBDA_L1;
        const double elr = el * HC_DEG2RAD, azr = az * HC_DEG2RAD;
        const double ex = cos(elr) * sin(azr), ey = cos(elr) * cos(azr), ez = sin(elr);

        /* true single difference (ant1 aft - ant2 bow) in cycles */
        const double sd_true = g_cfg.baseline_m * (bx * ex + by * ey + bz * ez) / lam;

        const double va = urand() * 5.0;                       /* arbitrary channel phase */
        const double vb = va - sd_true + floor(urand() * 13.0);/* different integer ambiguity */
        const double fa = va + urand() * noise_cyc;
        const double fb = vb + urand() * noise_cyc;

        e1->chan[i].key = e1->geo[i].key = (uint16_t)(1 + i);
        e1->chan[i].sig = sig;
        e1->chan[i].snr = 46;
        e1->chan[i].lock = 5;
        e1->chan[i].carr_frac = (float)(fa - floor(fa));

        e2->chan[i].key = (uint16_t)(1 + i);
        e2->chan[i].sig = sig;
        e2->chan[i].snr = 45;
        e2->chan[i].lock = 5;
        e2->chan[i].carr_frac = (float)(fb - floor(fb));

        e1->geo[i].cno = 46;
        e1->geo[i].elev = (int8_t)lround(el);
        e1->geo[i].azim = (int16_t)lround(az);
        e1->geo[i].pseudorange = 2.1e7 + 1.0e5 * i;
    }
}

static float ang_err(double a, double b)
{
    return fabsf(hc_ang_diff_deg((float)a, (float)b));
}

/* ---------------------------------------------------------------- multi-GNSS
 * Fixture with real signal diversity: GPS L1CA, BDS B1I (one GEO channel, which
 * must join the B1I group), and BDS B2a on three of the same satellites.  Keys
 * are already in the joined convention the solver sees (BDS = 200 + PRN), so one
 * satellite can appear twice with two different signals.
 *
 * The receiver phases are built the way the observable is really built:
 *
 *   phi_r = arbitrary common phase
 *           -/+ (baseline geometry / lambda)     <- what we want to recover
 *           + integer ambiguity                  <- different per receiver
 *           + b(r, signal)                       <- RF chain hardware bias
 *           + f(signal) * dt_r                   <- receiver clock, in cycles
 *           + noise
 *
 * The last two terms are the point: a receiver clock error enters EVERY channel
 * scaled by that channel's frequency, and a hardware bias is per signal.  Both
 * vanish if, and only if, every double difference stays inside one signal group.
 * 500 ns of clock is 787 cycles at L1 and 588 at L5, so letting signals share a
 * double difference throws in a random ~0.5 cycle per channel - and the attitude
 * search answers by walking through every heading in turn. */
static const struct {
    uint16_t key, sig;
    double   el, az;
} MULTI_SKY[] = {
    {   5, 0x0002, 62,  25 }, {  12, 0x0002, 35, 140 }, {  18, 0x0002, 21, 250 },
    {  24, 0x0002, 48, 310 }, {  29, 0x0002, 15,  70 },
    { 201, 0x0020, 55, 200 }, { 202, 0x0020, 40,  60 }, { 203, 0x0021, 28, 330 },
    { 205, 0x0020, 12, 120 },
    { 201, 0x0420, 55, 200 }, { 202, 0x0420, 40,  60 }, { 203, 0x0420, 28, 330 },
};
#define MULTI_N ((int)(sizeof MULTI_SKY / sizeof MULTI_SKY[0]))
#define MULTI_GROUPS 3   /* 0x0002, 0x0020 (GEO folded in), 0x0420 */

static double sig_freq_hz(uint16_t sig)
{
    return 299792458.0 / (double)hd_sig_wavelength(sig);
}

static void build_epochs_multi(double heading_deg, double pitch_deg, double noise_cyc,
                               double clock_s, double isb_cyc, double isb_mismatch_cyc,
                               int snr, hc_epoch_t *e1, hc_epoch_t *e2)
{
    memset(e1, 0, sizeof *e1);
    memset(e2, 0, sizeof *e2);

    double bx, by, bz;
    model_baseline(heading_deg, pitch_deg, 0.0, &bx, &by, &bz);

    e1->have_raw = e2->have_raw = true;
    e1->t_epoch = e2->t_epoch = 302400.0;
    e1->nchan = e2->nchan = MULTI_N;
    e1->ngeo = MULTI_N;

    for (int i = 0; i < MULTI_N; i++) {
        const double elr = MULTI_SKY[i].el * HC_DEG2RAD, azr = MULTI_SKY[i].az * HC_DEG2RAD;
        const double ex = cos(elr) * sin(azr), ey = cos(elr) * cos(azr), ez = sin(elr);
        const double lam = (double)hd_sig_wavelength(MULTI_SKY[i].sig);
        const double sd_true = g_cfg.baseline_m * (bx * ex + by * ey + bz * ez) / lam;
        const double clk = sig_freq_hz(MULTI_SKY[i].sig) * clock_s;
        /* Same module model in both receivers => the chain bias is identical and
         * cancels inside a group.  isb_mismatch_cyc models the two physical modules
         * differing, and it is applied to receiver 2 only, on B2a only. */
        const double isb  = isb_cyc;
        const double isb2 = isb_cyc + ((MULTI_SKY[i].sig == 0x0420) ? isb_mismatch_cyc : 0.0);

        const double a  = urand() * 7.0;                        /* common phase */
        const double p1 = a + isb + urand() * noise_cyc;
        const double p2 = a - sd_true + floor(urand() * 11.0)
                          + isb2 + clk + urand() * noise_cyc;

        e1->chan[i].key = e1->geo[i].key = e2->chan[i].key = MULTI_SKY[i].key;
        e1->chan[i].sig = e2->chan[i].sig = MULTI_SKY[i].sig;
        e1->chan[i].snr = e2->chan[i].snr = (uint8_t)snr;
        e1->chan[i].lock = e2->chan[i].lock = 5;
        e1->chan[i].carr_frac = (float)(p1 - floor(p1));
        e2->chan[i].carr_frac = (float)(p2 - floor(p2));

        e1->geo[i].cno  = (uint8_t)snr;
        e1->geo[i].elev = (int8_t)MULTI_SKY[i].el;
        e1->geo[i].azim = (int16_t)MULTI_SKY[i].az;
        e1->geo[i].pseudorange = 2.1e7 + 1.0e5 * i;
    }
}

/* one epoch of the multi-GNSS case, fed through the IMU + solver as the task does */
static void feed_multi(hc_epoch_t *e1, hc_epoch_t *e2, long long us)
{
    float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
    g_now = us;
    hc_solver_imu(a3, g3, 0.01f, us);
    hc_solver_gnss(e1, e2, 0.0f);
}


int main(void)
{
    /* Debug view honesty: before the first real sample there is no angle, and a
     * zero-initialised struct would otherwise print a plausible 0.00 deg. */
    {
        const hc_solver_diag_t d0 = hc_solver_diag();
        CHECK(isnan(d0.best_heading_deg));
        CHECK(isnan(d0.rms_cycles));
        CHECK(isnan(d0.mag_heading_raw_deg));
    }

    g_cfg.baseline_m = 0.5f;
    g_cfg.heading_offset_deg = 0.0f;
    g_cfg.declination_set = false;
    g_cfg.declination_deg = 0.0f;
    g_cfg.mag_calibrated = false;
    g_cfg.mag_scale[0] = g_cfg.mag_scale[1] = g_cfg.mag_scale[2] = 1.0f;

    hc_solver_init();

    struct { double h, p, noise; int nsat; bool expect_fix; double tol_deg; } cases[] = {
        { 123.4, 2.0, 0.005, 10, true, 0.6 },
        { 359.7, 0.0, 0.005, 12, true, 0.6 },
        { 0.4,  -3.0, 0.005, 12, true, 0.6 },
        /* 0.020 cycle per receiver is ~0.04 cycle of double-difference noise: with
         * only 6 double differences left after splitting L1 from L5, the formal
         * heading sigma on a 0.5 m baseline is ~0.4 deg, so a 1 deg result is the
         * noise doing what noise does.  The 0.6 deg bound used to pass only because
         * the L5 channels were being predicted with a 2.165x wrong wavelength and
         * differenced against an L1 reference - i.e. because of the bugs this pass
         * fixed. */
        { 271.0, 1.0, 0.020,  8, true, 1.5 },
        {  45.0, 0.0, 0.005,  3, false, 0.0 },   /* too few satellites */
    };

    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        hc_epoch_t e1, e2;
        build_epochs(cases[k].h, cases[k].p, cases[k].noise, cases[k].nsat, &e1, &e2);
        /* Two epochs per case: the solver refuses to believe a fix that disagrees
         * with the previously accepted one until the next epoch reproduces it
         * (AR confirmation gate). The first pass is the candidate, the second is
         * the confirmation. */
        for (int pass = 0; pass < 2; pass++) {
            float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
            const long long t = 1000000 + 10000 * (long long)(2 * k + pass);
            hc_solver_imu(a3, g3, 0.01f, t);
            g_now = t;
            hc_solver_gnss(&e1, &e2, 0.0f);
        }
        const hc_solver_diag_t d = hc_solver_diag();
        const hc_nav_t n = hc_solver_nav();

        printf("case %u: truth h=%.1f p=%.1f nsat=%d -> h=%.2f (err %.3f) rms=%.4f "
               "2nd=%.4f@%.0f deg fix=%s navvalid=%d src=%d\n",
               (unsigned)k, cases[k].h, cases[k].p, cases[k].nsat,
               (double)d.best_heading_deg, (double)ang_err(d.best_heading_deg, cases[k].h),
               (double)d.rms_cycles, (double)d.second_rms_cycles, (double)d.second_sep_deg,
               d.fix ? "YES" : "no", n.valid, (int)n.src);

        CHECK(d.fix == cases[k].expect_fix);
        if (cases[k].expect_fix) {
            CHECK(ang_err(d.best_heading_deg, cases[k].h) < cases[k].tol_deg);
            /* Two signal groups in this fixture (GPS-L1CA + GPS-L5): each group
             * spends one channel as its own reference, so the honest double-
             * difference count is nsat - ngroups, not nsat - 1. */
            CHECK(d.n_dd == cases[k].nsat - 2);
            CHECK(d.n_grp == 2);
            /* the EKF must follow a validated fix */
            CHECK(n.valid && n.src == HC_SRC_GNSS);
            CHECK(ang_err(n.heading_true_deg, cases[k].h) < cases[k].tol_deg + 0.5f);
        } else {
            CHECK(d.n_sat == cases[k].nsat);
        }
    }

    /* ---- AR confirmation gate: one lucky epoch must not move the heading ---- */
    hc_solver_init();
    for (int i = 0; i < 2; i++) {           /* establish a fix at 120 deg */
        hc_epoch_t e1, e2;
        build_epochs(120.0, 0.0, 0.005, 12, &e1, &e2);
        float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
        const long long t = 2000000 + 1000000 * (long long)i;
        hc_solver_imu(a3, g3, 0.01f, t);
        g_now = t;
        hc_solver_gnss(&e1, &e2, 0.0f);
    }
    CHECK(hc_solver_diag().fix == true);
    CHECK(ang_err(hc_solver_diag().best_heading_deg, 120.0f) < 0.6f);

    {
        /* A 100 deg jump that passes the 3x test must be held back for one epoch. */
        hc_epoch_t e1, e2;
        build_epochs(220.0, 0.0, 0.005, 12, &e1, &e2);
        float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
        g_now = 3000000;
        hc_solver_imu(a3, g3, 0.01f, 3000000);
        hc_solver_gnss(&e1, &e2, 0.0f);
        printf("gate: single disagreeing epoch -> fix=%s (must be no)\n",
               hc_solver_diag().fix ? "YES" : "no");
        CHECK(hc_solver_diag().fix == false);

        g_now = 4000000;
        hc_solver_imu(a3, g3, 0.01f, 4000000);
        hc_solver_gnss(&e1, &e2, 0.0f);      /* reproduced => believed */
        printf("gate: reproduced epoch -> fix=%s (must be YES)\n",
               hc_solver_diag().fix ? "YES" : "no");
        CHECK(hc_solver_diag().fix == true);
        CHECK(ang_err(hc_solver_diag().best_heading_deg, 220.0f) < 0.6f);
    }

    /* ---- residual outlier rejection: one slipped channel must not decide ---- */
    hc_solver_init();
    {
        hc_epoch_t e1, e2;
        build_epochs(100.0, 1.0, 0.005, 12, &e1, &e2);
        /* a 0.34 cycle slip on one channel of receiver 1 */
        e1.chan[4].carr_frac = (float)(e1.chan[4].carr_frac + 0.34);
        bool fixed_ok = false;
        float hdg = 0.0f;
        /* Three epochs: the first passes the 3x test only after the slip is pruned,
         * and the AR confirmation gate then demands a second agreeing epoch. */
        for (int pass = 0; pass < 3; pass++) {
            float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
            const long long t = 5000000 + 1000000 * (long long)pass;
            hc_solver_imu(a3, g3, 0.01f, t);
            g_now = t;
            hc_solver_gnss(&e1, &e2, 0.0f);
            fixed_ok = hc_solver_diag().fix;
            hdg = hc_solver_diag().best_heading_deg;
            printf("   pass %d: h=%.2f rms=%.4f 2nd=%.4f @ %.0f deg fix=%s pruned=%d\n",
                   pass, (double)hc_solver_diag().best_heading_deg,
                   (double)hc_solver_diag().rms_cycles,
                   (double)hc_solver_diag().second_rms_cycles,
                   (double)hc_solver_diag().second_sep_deg,
                   fixed_ok ? "YES" : "no", hc_solver_diag().n_outlier);
        }
        const hc_solver_diag_t d = hc_solver_diag();
        printf("outlier: slipped ch -> h=%.2f (err %.2f) rms=%.4f worst=%.3f "
               "inliers=%d dropped=%d fix=%s\n",
               (double)hdg, (double)ang_err(hdg, 100.0), (double)d.rms_cycles,
               (double)d.worst_res_cycles, d.n_inlier, d.n_outlier,
               fixed_ok ? "YES" : "no");
        CHECK(ang_err(hdg, 100.0) < 0.6f);
        CHECK(d.n_outlier >= 1);
        CHECK(fixed_ok);
    }

    /* ---- zero-baseline style noise statistic over many epochs ---- */
    hc_solver_init();
    for (int i = 0; i < 40; i++) {
        hc_epoch_t e1, e2;
        build_epochs(60.0, 0.0, 0.005, 12, &e1, &e2);
        g_now = 1000000 + 1000000 * (long long)i;
        { float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
          hc_solver_imu(a3, g3, 0.01f, g_now); }
        hc_solver_gnss(&e1, &e2, 0.0f);
    }
    const hc_nav_t nc = hc_solver_nav();
    printf("EKF after 40 epochs at truth 60 deg: hdg=%.2f err=%.3f valid=%d src=%d",
           (double)nc.heading_true_deg, (double)ang_err(nc.heading_true_deg, 60.0),
           nc.valid, (int)nc.src); puts("");
    CHECK(ang_err(nc.heading_true_deg, 60.0) < 0.30f);

    const hc_solver_diag_t d = hc_solver_diag();
    printf("\nDD sigma after 40 epochs = %.4f cycle (input noise 0.005 cyc/receiver, n=%u)\n",
           (double)d.dd_sigma_cycles, d.dd_sigma_n);
    CHECK(d.dd_sigma_cycles > 0.003f && d.dd_sigma_cycles < 0.020f);

    /* ================= P0-2: per-signal groups vs a real receiver clock =========
     * 500 ns of relative clock between the two modules is 787 cycles at L1 and 588
     * at L5, and the two frequencies do not differ by a whole number of cycles, so
     * any double difference that crosses a signal boundary is random to within half
     * a cycle.  A 0.35 cycle RF-chain bias is added too: identical in both receivers
     * (same module model), so it cancels inside a group.  With one global reference
     * star this fixture produced a heading walking through 0-360 deg every epoch. */
    hc_solver_init();
    for (int pass = 0; pass < 2; pass++) {
        hc_epoch_t e1, e2;
        build_epochs_multi(213.0, 2.0, 0.004, 500e-9, 0.35, 0.0, 46, &e1, &e2);
        feed_multi(&e1, &e2, 6000000 + 1000000 * pass);
    }
    {
        const hc_solver_diag_t d = hc_solver_diag();
        printf("multi-GNSS + 500 ns clock + 0.35 cyc ISB: h=%.2f (err %.3f) rms=%.4f "
               "2nd=%.4f @ %.0f deg | groups=%d ndd=%d sigma_dd=%.4f fix=%s\n",
               (double)d.best_heading_deg, (double)ang_err(d.best_heading_deg, 213.0),
               (double)d.rms_cycles, (double)d.second_rms_cycles, (double)d.second_sep_deg,
               d.n_grp, d.n_dd, (double)d.dd_sigma_cycles, d.fix ? "YES" : "no");
        CHECK(d.n_grp == MULTI_GROUPS);
        CHECK(d.n_dd == MULTI_N - MULTI_GROUPS);
        CHECK(d.fix);
        CHECK(ang_err(d.best_heading_deg, 213.0) < 1.0f);
        CHECK(d.rms_cycles < 0.02f);
        /* the clock must not leak into the noise estimate either */
        CHECK(d.dd_sigma_cycles < 0.02f);
    }

    /* ============ per-receiver chain bias: does it survive a DD? ============
     * The review worried that the two physical modules have different RF chain
     * biases per signal (0.35 cycle here on B2a).  Measured against the physics,
     * that bias cancels: it is constant over the satellites of a group, and a
     * double difference subtracts two satellites measured by the SAME chain, so it
     * is gone.  What does NOT cancel is anything scaled by frequency - the receiver
     * clock term of the test above - which is exactly why the groups exist.  A
     * per-SATELLITE difference (cable length, antenna phase centre) survives as a
     * constant and is absorbed by the integer ambiguity.  This case pins the
     * behaviour down so nobody "fixes" the wrong term later. */
    hc_solver_init();
    for (int pass = 0; pass < 2; pass++) {
        hc_epoch_t e1, e2;
        build_epochs_multi(213.0, 2.0, 0.004, 120e-9, 0.0, 0.35, 46, &e1, &e2);
        feed_multi(&e1, &e2, 9000000 + 1000000 * pass);
    }
    {
        const hc_solver_diag_t d = hc_solver_diag();
        printf("B2a chain bias differs 0.35 cyc between the two modules: h=%.2f (err %.2f) "
               "rms=%.4f groups=%d pruned=%d fix=%s\n",
               (double)d.best_heading_deg, (double)ang_err(d.best_heading_deg, 213.0),
               (double)d.rms_cycles, d.n_grp, d.n_outlier, d.fix ? "YES" : "no");
        CHECK(d.fix);
        CHECK(ang_err(d.best_heading_deg, 213.0) < 1.0f);
        CHECK(d.n_outlier == 0);           /* nothing to throw away: it cancelled */
        CHECK(d.rms_cycles < 0.02f);
    }

    /* ================= P0-3: the RMS must be on a real scale =================
     * Everything at 27 dB-Hz (so every weight sits on the 0.2 floor) with 0.08 cycle
     * of phase noise per receiver: the double-difference residual scale is
     * 2 * 0.08 = 0.16 cycle.  Dividing sum(w*r*r) by the DD count instead of by
     * sum(w) reported it a factor sqrt(0.2) = 0.45 smaller, which put a noisy fit
     * under the 0.10 cycle fix gate and let the outlier pass prune the satellites
     * that disagreed with it. */
    hc_solver_init();
    for (int pass = 0; pass < 2; pass++) {
        hc_epoch_t e1, e2;
        build_epochs_multi(120.0, 0.0, 0.080, 60e-9, 0.0, 0.0, 27, &e1, &e2);
        feed_multi(&e1, &e2, 12000000 + 1000000 * pass);
    }
    {
        const hc_solver_diag_t d = hc_solver_diag();
        printf("low SNR (w=0.2) + 0.08 cyc noise: rms=%.4f (true DD scale 0.160) "
               "2nd=%.4f fix=%s\n",
               (double)d.rms_cycles, (double)d.second_rms_cycles, d.fix ? "YES" : "no");
        CHECK(d.rms_cycles > 0.55f * 0.160f);   /* not shrunk by sqrt(weight) */
        CHECK(d.rms_cycles < 0.30f);            /* and not invented either */
        CHECK(d.rms_cycles > 0.10f);            /* above the fix gate */
        CHECK(!d.fix);
    }

    /* ================= P0-4: DD noise, not crystal noise =================
     * The clock wanders 20 ns per epoch: 31.5 cycles at L1, 31.2 at B1I and 23.5 at
     * L5, so every SINGLE difference jumps by a random fraction of a cycle each
     * second while the double differences must not move at all.  Keying the history
     * by satellite alone (instead of satellite + signal) would additionally let the
     * L1 and B2a channels of 201/202/203 overwrite one another, which shows up here
     * as the same ~0.3 cycle floor the bench reported as "0.2058". */
    hc_solver_init();
    for (int i = 0; i < 12; i++) {
        hc_epoch_t e1, e2;
        build_epochs_multi(60.0, 0.0, 0.003, 20e-9 * (double)i, 0.0, 0.0, 46, &e1, &e2);
        feed_multi(&e1, &e2, 20000000 + 1000000LL * (long long)i);
    }
    {
        const hc_solver_diag_t d = hc_solver_diag();
        printf("clock wandering 20 ns/epoch: sigma_dd=%.4f cyc over %u deltas "
               "(injected phase noise 0.003 cyc/receiver)\n",
               (double)d.dd_sigma_cycles, d.dd_sigma_n);
        CHECK(d.dd_sigma_n >= 40u);
        CHECK(d.dd_sigma_cycles < 0.020f);
    }

    /* ---- heading must never leave [0,360) ---- */
    for (int t = 0; t < 20; t++) {
        const float v = hc_wrap360f((float)(urand() * 5000.0));
        CHECK(v >= 0.0f && v < 360.0f);
    }

    /* ---- fail-silent: NaN IMU must drop validity ---- */
    float acc[3] = { 0, 0, 9.81f }, gyr[3] = { 0, 0, 0.01f };
    g_now = 40000000;
    hc_solver_imu(acc, gyr, 0.01f, g_now);
    { hc_epoch_t e1, e2; build_epochs(88.0, 0.0, 0.005, 12, &e1, &e2); hc_solver_gnss(&e1, &e2, 0.0f); }
    hc_nav_t n1 = hc_solver_nav();
    printf("with healthy IMU+fix: valid=%d src=%d hdg=%.2f hdg_mag=%.2f", n1.valid, (int)n1.src,
           (double)n1.heading_true_deg, (double)n1.heading_mag_deg); puts("");
    CHECK(n1.valid);
    CHECK(isnan(n1.heading_mag_deg)); /* Codex review 2026-12-04: variation is unknown. */
    acc[0] = NAN;
    g_now += 20000;
    hc_solver_imu(acc, gyr, 0.01f, g_now);
    const hc_nav_t n2 = hc_solver_nav();
    printf("after NaN IMU: valid=%d src=%d hdg_true=%s hdg_mag=%s\n",
           n2.valid, (int)n2.src,
           isnan(n2.heading_true_deg) ? "nan" : "number",
           isnan(n2.heading_mag_deg)  ? "nan" : "number");
    CHECK(!n2.valid);
    /* The magnetic heading is derived from the fused heading, so it has to be
     * suppressed together with the true one: a free-running gyro state dressed up
     * as "magnetic heading" is a number nothing measured. */
    CHECK(isnan(n2.heading_true_deg));
    CHECK(isnan(n2.heading_mag_deg));

    /* Codex review 2026-12-04: regression tests for validity and hold expiry. */
    hc_solver_init();
    CHECK(hc_solver_diag().gnss_age_ms == -1);
    for (int k = 0; k < 2; k++) {
        hc_epoch_t e1, e2;
        build_epochs(60, 0, 0.001, 12, &e1, &e2);
        feed_multi(&e1, &e2, 100000000LL + k * 1000000LL);
    }
    CHECK(hc_solver_nav().gnss_fix);
    for (int k = 1; k <= 62; k++) {
        hc_epoch_t e1, e2;
        /* Alternate plausible but unconfirmed solutions; neither renews hold. */
        build_epochs(k % 2 ? 160 : 260, 0, 0.001, 12, &e1, &e2);
        feed_multi(&e1, &e2, 101000000LL + k * 1000000LL);
        CHECK(!hc_solver_nav().gnss_fix);
    }
    CHECK(!hc_solver_nav().valid);
    CHECK(isnan(hc_solver_nav().heading_true_deg));
    for (int axis = 0; axis < 6; axis++) {
        float a[3] = {0, 0, 9.81f}, g[3] = {0, 0, 0};
        hc_epoch_t e1, e2;
        hc_solver_init();
        for (int k = 0; k < 2; k++) {
            build_epochs(60, 0, 0.001, 12, &e1, &e2);
            feed_multi(&e1, &e2, g_now + 1000000);
        }
        CHECK(hc_solver_nav().valid);
        if (axis < 3) a[axis] = NAN; else g[axis - 3] = NAN;
        g_now += 10000;
        hc_solver_imu(a, g, 0.01f, g_now);
        CHECK(!hc_solver_nav().valid);
    }
    /* Calibrated magnetic heading remains usable without inventing true north. */
    hc_solver_init();
    g_cfg.mag_calibrated = true;
    g_cfg.declination_set = false;
    g_cfg.mag_yaw_deg = 0;
    g_cfg.mount_roll_deg = g_cfg.mount_pitch_deg = 0;
    float ma[3] = {45, 0, 0}, aa[3] = {0, 0, 9.81f}, gg[3] = {0};
    hc_solver_imu(aa, gg, 0.01f, ++g_now);
    hc_solver_mag(ma, g_now);
    CHECK(hc_solver_nav().mag_valid);
    CHECK(!hc_solver_nav().valid);
    CHECK(isnan(hc_solver_nav().heading_true_deg));
    CHECK(fabsf(hc_solver_nav().heading_mag_deg) < 0.01f);
    /* Rotation sense: the board is right-handed with Z up and X forward,
     * so Y points left. Facing east (heading 90 deg) the horizontal field
     * lies along sensor +Y; turning clockwise must INCREASE the heading.
     * The old atan2(-Hy,Hx) mirrored the compass (turn left -> needle right). */
    {
        float m_e[3] = { 0.0f, 45.0f, 0.0f };
        hc_solver_imu(aa, gg, 0.01f, ++g_now);
        hc_solver_mag(m_e, g_now);
        CHECK(hc_solver_nav().mag_valid);
        CHECK(fabsf(hc_solver_nav().heading_mag_deg - 90.0f) < 0.01f);
        float m_w[3] = { 0.0f, -45.0f, 0.0f };
        hc_solver_imu(aa, gg, 0.01f, ++g_now);
        hc_solver_mag(m_w, g_now);
        CHECK(fabsf(hc_solver_nav().heading_mag_deg - 270.0f) < 0.01f);
    }
    /* Gyro sense: with the board Z up, a positive gyro Z rate is a LEFT turn.
     * Clockwise heading and ROT must both DECREASE; the old code integrated
     * +gyro_z and therefore fought the magnetometer (published needle turned
     * opposite to the raw compass needle). */
    {
        hc_solver_init();
        g_cfg.mag_calibrated = true;
        g_cfg.declination_set = true;
        g_cfg.declination_deg = 0.0f;
        g_cfg.mag_yaw_deg = 0.0f;
        g_cfg.mount_roll_deg = g_cfg.mount_pitch_deg = 0.0f;
        float m0[3] = { 45.0f, 0.0f, 0.0f };
        float aa0[3] = { 0.0f, 0.0f, 9.81f }, g0[3] = { 0.0f, 0.0f, 0.0f };
        hc_solver_imu(aa0, g0, 0.01f, ++g_now);
        hc_solver_mag(m0, g_now);
        float gl[3] = { 0.0f, 0.0f, 0.5f };   /* positive Z = CCW / left turn */
        for (int k = 0; k < 5; k++) {
            hc_solver_imu(aa0, gl, 0.01f, ++g_now);
        }
        const hc_nav_t ng = hc_solver_nav();
        CHECK(ng.valid);
        CHECK(ng.rot_rads < -0.4f);
        CHECK(ng.heading_true_deg > 355.0f && ng.heading_true_deg <= 360.0f);
    }
    /* Codex review 2026-12-05: a pitched fore-aft baseline is independent
     * of board roll. Observations come from the zero-roll reference fixture. */
    for (int roll = -60; roll <= 60; roll += 60) {
        hc_solver_init();
        g_cfg.mag_calibrated = false;
        g_cfg.mount_roll_deg = (float)roll;
        g_cfg.mount_pitch_deg = 0;
        g_cfg.baseline_m = 0.73f;
        for (int k = 0; k < 2; k++) {
            hc_epoch_t e1, e2;
            build_epochs(123, 10, 0.0001, 12, &e1, &e2);
            feed_multi(&e1, &e2, g_now + 1000000);
        }
        hc_solver_diag_t d = hc_solver_diag();
        printf("Codex roll=%d truth=123/10 solved=%.2f/%.2f fix=%d\n",
               roll, d.best_heading_deg, d.best_pitch_deg, d.fix);
        CHECK(d.fix);
        CHECK(ang_err(d.best_heading_deg, 123) < 0.5);
        CHECK(fabsf(d.best_pitch_deg - 10) < 0.5);
    }
    /* Codex review 2026-12-05: observations outside the IMU search window
     * must never drag the moving refinement centre past that window. */
    for (int pitch = -25; pitch <= 25; pitch += 50) {
        for (int heading = 0; heading < 360; heading += 30) {
            hc_solver_init();
            g_cfg.mount_roll_deg = g_cfg.mount_pitch_deg = 0;
            hc_epoch_t e1, e2;
            build_epochs(heading, pitch, 0.0001, 12, &e1, &e2);
            feed_multi(&e1, &e2, g_now + 1000000);
            hc_solver_diag_t d = hc_solver_diag();
            CHECK(isfinite(d.best_pitch_deg));
            CHECK(fabsf(d.best_pitch_deg) <= 15.001f);
        }
    }

    /* 11. External RTK heading path (LC29H(EA) $PQTMTAR / $xxHDT) */
    {
        printf("ext:    LC29H external heading (float suppressed, fixed fused, offset applied)\n");
        hc_solver_init();
        g_cfg.heading_offset_deg = 5.0f;
        g_cfg.declination_deg    = -3.0f;
        g_cfg.declination_set    = true;
        g_now = 10000000;
        const float acc[3] = { 0.0f, 0.0f, 9.81f };
        const float gyr[3] = { 0.0f, 0.0f, 0.0f };
        hc_solver_imu(acc, gyr, 0.01f, g_now);

        /* Float heading (quality=5, fixed=false) must NOT publish heading */
        hc_ext_heading_t h = {
            .valid = true, .fixed = false, .quality = 5, .used_sv = 16,
            .heading_deg = 210.0f, .pitch_deg = 1.2f, .roll_deg = NAN,
            .baseline_m = 0.73f, .acc_heading_deg = 2.0f, .acc_pitch_deg = 1.0f,
            .stamp_us = g_now, .from_tar = true,
        };
        hc_solver_ext_heading(&h);
        hc_nav_t nav = hc_solver_nav();
        hc_solver_diag_t d = hc_solver_diag();
        CHECK(!nav.valid && !nav.gnss_fix && nav.src == HC_SRC_NONE);
        CHECK(!isfinite(nav.heading_true_deg));
        CHECK(isfinite(d.best_heading_deg) && fabsf(d.best_heading_deg - 210.0f) < 0.01f);

        /* Fixed heading (quality=4, fixed=true) must publish heading + offset.
         * A >10 deg jump now needs GNSS_CONFIRM_FRAMES (3) consistent samples
         * before it is accepted, so a single bogus Fixed frame cannot snap it. */
        h.fixed = true;
        h.quality = 4;
        h.acc_heading_deg = 0.15f;
        for (int k = 0; k < 3; k++) {
            g_now += 100000;
            h.stamp_us = g_now;
            hc_solver_ext_heading(&h);
        }
        nav = hc_solver_nav();
        d = hc_solver_diag();
        CHECK(nav.valid && nav.gnss_fix && nav.src == HC_SRC_GNSS);
        CHECK(fabsf(hc_ang_diff_deg(nav.heading_true_deg, 215.0f)) < 0.2f);
        CHECK(isfinite(d.accepted_fix_deg) && fabsf(d.accepted_fix_deg - 210.0f) < 0.01f);
        g_cfg.heading_offset_deg = 0.0f;

        /* P0-1: a single 20 deg GNSS outlier with a stationary gyro must be
         * rejected (pending confirmation), not snap the published heading. */
        hc_solver_init();
        memset(&g_cfg, 0, sizeof g_cfg);
        g_cfg.baseline_m = 0.73f;
        g_cfg.declination_set = true;
        g_cfg.declination_deg = -3.0f;
        g_now = 5000000;
        hc_solver_imu(acc, gyr, 0.01f, g_now);
        h = (hc_ext_heading_t){
            .valid = true, .fixed = true, .quality = 4, .used_sv = 20,
            .heading_deg = 100.0f, .pitch_deg = 0.0f, .roll_deg = NAN,
            .baseline_m = 0.73f, .acc_heading_deg = 0.4f, .acc_pitch_deg = 0.5f,
            .stamp_us = g_now, .from_tar = true,
        };
        for (int k = 0; k < 3; k++) {
            g_now += 50000;
            hc_solver_imu(acc, gyr, 0.01f, g_now);
            h.stamp_us = g_now;
            hc_solver_ext_heading(&h);
        }
        const float h_good = hc_solver_nav().heading_true_deg;
        /* one outlier frame 20 deg away */
        g_now += 50000;
        hc_solver_imu(acc, gyr, 0.01f, g_now);
        h.heading_deg = 120.0f;
        h.stamp_us = g_now;
        hc_solver_ext_heading(&h);
        const hc_nav_t nav_out = hc_solver_nav();
        const hc_solver_diag_t d_out = hc_solver_diag();
        CHECK(fabsf(hc_ang_diff_deg(nav_out.heading_true_deg, h_good)) < 0.5f);
        CHECK(d_out.gnss_reject > 0);
        CHECK(!isfinite(d_out.accepted_fix_deg) ||
              fabsf(d_out.accepted_fix_deg - 100.0f) < 2.0f);

        /* Accel shock rejects GNSS updates (P0-1). */
        {
            const float shock_acc[3] = { 0.0f, 0.0f, 14.0f };
            g_now += 50000;
            hc_solver_imu(shock_acc, gyr, 0.01f, g_now);
            h.heading_deg = 100.0f;
            h.stamp_us = g_now;
            const float before = hc_solver_nav().heading_true_deg;
            hc_solver_ext_heading(&h);
            CHECK(hc_solver_diag().acc_shock);
            CHECK(fabsf(hc_ang_diff_deg(hc_solver_nav().heading_true_deg, before)) < 0.5f);
            CHECK(!hc_solver_nav().gnss_fix);
        }
    }

    /* Full 3x3 soft-iron / axis-misalignment matrix: with a cross term the
     * old diagonal-only calibration produced a sinusoidal heading error; the
     * matrix must map the known raw vectors back to the true heading. */
    {
        hc_solver_init();
        memset(&g_cfg, 0, sizeof g_cfg);
        g_cfg.mag_calibrated = true;
        g_cfg.mag_offset[0] = 10.0f;
        g_cfg.mag_offset[1] = -5.0f;
        g_cfg.mag_offset[2] = 2.0f;
        g_cfg.mag_scale[0] = g_cfg.mag_scale[1] = g_cfg.mag_scale[2] = 1.0f;
        /* A symmetric soft-iron distortion + cross-axis coupling. */
        const float M[3][3] = {
            { 1.05f, 0.12f, 0.03f },
            { 0.12f, 0.92f, -0.04f },
            { 0.03f, -0.04f, 1.02f },
        };
        memcpy(g_cfg.mag_mat, M, sizeof M);
        g_cfg.mag_mat_set = true;
        g_cfg.mag_field_nominal_uT = 45.0f;
        g_cfg.declination_set = false;
        g_cfg.mag_yaw_deg = g_cfg.mount_roll_deg = g_cfg.mount_pitch_deg = 0.0f;
        const float acc[3] = { 0.0f, 0.0f, 9.81f };
        const float gyr[3] = { 0.0f, 0.0f, 0.0f };
        for (int k = 0; k < 4; k++) {
            float psi = (float)k * 90.0f * HC_DEG2RAD;
            /* Horizontal field c = [45 cos(psi), 45 sin(psi), 0] for heading psi
             * (sensor y = port, atan2(Hy,Hx) = psi). Invert the matrix to get raw. */
            float c[3] = { 45.0f * cosf(psi), 45.0f * sinf(psi), 0.0f };
            const double D = acos(-1.0) / 180.0;
            double det = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1])
                       - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0])
                       + M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
            float inv[3][3];
            inv[0][0] = (M[1][1] * M[2][2] - M[1][2] * M[2][1]) / (float)det;
            inv[0][1] = (M[0][2] * M[2][1] - M[0][1] * M[2][2]) / (float)det;
            inv[0][2] = (M[0][1] * M[1][2] - M[0][2] * M[1][1]) / (float)det;
            inv[1][0] = inv[0][1];
            inv[1][1] = (M[0][0] * M[2][2] - M[0][2] * M[2][0]) / (float)det;
            inv[1][2] = (M[0][2] * M[1][0] - M[0][0] * M[1][2]) / (float)det;
            inv[2][0] = inv[0][2];
            inv[2][1] = inv[1][2];
            inv[2][2] = (M[0][0] * M[1][1] - M[0][1] * M[1][0]) / (float)det;
            float raw[3];
            for (int i = 0; i < 3; i++) {
                raw[i] = inv[i][0] * c[0] + inv[i][1] * c[1] + inv[i][2] * c[2]
                         + g_cfg.mag_offset[i];
            }
            (void)D;
            g_now += 10000;
            hc_solver_imu(acc, gyr, 0.01f, g_now);
            hc_solver_mag(raw, g_now);
            const hc_nav_t n = hc_solver_nav();
            CHECK(n.mag_valid);
            CHECK(fabsf(hc_ang_diff_deg(n.heading_mag_deg, (float)k * 90.0f)) < 0.05f);
        }
        g_cfg.mag_mat_set = false;
    }

    /* Static gyro-bias observer: a 0.45 deg/s residual rate at rest must be
     * learned and ROT must decay to ~0, otherwise the jig's QUIET wait times
     * out at every point (report 2026-12-31 section 7.3). */
    {
        hc_solver_init();
        memset(&g_cfg, 0, sizeof g_cfg);
        g_cfg.mag_calibrated = true;
        g_cfg.declination_set = true;
        g_cfg.declination_deg = 0.0f;
        g_cfg.mag_yaw_deg = 0.0f;
        g_cfg.mount_roll_deg = g_cfg.mount_pitch_deg = 0.0f;
        g_cfg.mag_offset[0] = g_cfg.mag_offset[1] = g_cfg.mag_offset[2] = 0.0f;
        g_cfg.mag_scale[0] = g_cfg.mag_scale[1] = g_cfg.mag_scale[2] = 1.0f;
        g_cfg.mag_field_nominal_uT = 45.0f;
        const float acc[3] = { 0.0f, 0.0f, 9.81f };
        /* gyro Z = -0.45 deg/s => clockwise heading rate +0.45 deg/s (bench offset) */
        const float gyr[3] = { 0.0f, 0.0f, (float)(-0.45 * HC_DEG2RAD) };
        const float raw[3] = { 45.0f, 0.0f, 0.0f };
        g_now = 20000000;
        for (int i = 0; i < 2000; i++) {           /* 20 s at 100 Hz */
            g_now += 10000;
            hc_solver_imu(acc, gyr, 0.01f, g_now);
            if ((i % 10) == 0) {
                hc_solver_mag(raw, g_now);
            }
        }
        const hc_nav_t n = hc_solver_nav();
        printf("gyro-bias observer: rot=%.4f deg/s heading=%.3f deg\n",
               (double)(n.rot_rads * HC_RAD2DEG), (double)n.heading_true_deg);
        CHECK(fabsf(n.rot_rads * HC_RAD2DEG) < 0.05f);
        CHECK(fabsf(hc_ang_diff_deg(n.heading_true_deg, 0.0f)) < 1.0f);
    }

    /* ---- EKF covariance stability (regression: the update used p10-K1*p10 /
     * p11-K1*p11 instead of K*(H*P); P11 grew unbounded and P10 self-amplified
     * to -inf within seconds on the bench, exact signature every update). */
    {
        hc_solver_init();
        memset(&g_cfg, 0, sizeof g_cfg);
        g_cfg.baseline_m = 0.73f;
        const float acc[3] = { 0.0f, 0.0f, 9.81f }, gyr[3] = { 0, 0, 0 };
        g_now = 10000000;
        for (int i = 0; i < 6000; i++) {              /* 60 simulated seconds */
            g_now += 10000;
            hc_solver_imu(acc, gyr, 0.01f, g_now);
            if ((i % 10) == 0) {
                hc_ext_heading_t h;
                memset(&h, 0, sizeof h);
                h.valid = true; h.fixed = true; h.quality = 4;
                h.heading_deg = 136.0f; h.pitch_deg = 0.0f; h.roll_deg = NAN;
                h.baseline_m = 0.73f; h.acc_heading_deg = 0.4f;
                h.acc_pitch_deg = 0.5f; h.stamp_us = g_now; h.from_tar = true;
                hc_solver_ext_heading(&h);
            }
        }
        float P[4];
        hc_solver_ekf_cov(P);
        printf("EKF cov after 60 s steady: P00=%.3e P01=%.3e P10=%.3e P11=%.3e\n",
               P[0], P[1], P[2], P[3]);
        CHECK(isfinite(P[0]) && isfinite(P[1]) && isfinite(P[2]) && isfinite(P[3]));
        CHECK(P[0] > 0.0f && P[0] < 1e-2f);           /* heading var < (3.4 deg)^2 */
        CHECK(P[3] > 0.0f && P[3] < 1e-4f);           /* gyro-bias var bounded (rad/s)^2 */
        CHECK(P[2] > -1e-3f && P[2] < 1e-3f);         /* cross-cov bounded */
        hc_nav_t nav = hc_solver_nav();
        CHECK(nav.valid && nav.gnss_fix);
        CHECK(fabsf(hc_ang_diff_deg(nav.heading_true_deg, 136.0f)) < 0.3f);
    }

    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
