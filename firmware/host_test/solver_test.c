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
    const double h = h_deg * HC_DEG2RAD, p = p_deg * HC_DEG2RAD, r = r_deg * HC_DEG2RAD;
    *bx = sin(h) * cos(p) + cos(h) * sin(p) * sin(r);
    *by = cos(h) * cos(p) - sin(h) * sin(p) * sin(r);
    *bz = sin(p) * cos(r);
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

    struct { double h, p, noise; int nsat; bool expect_fix; } cases[] = {
        { 123.4, 2.0, 0.005, 10, true },
        { 359.7, 0.0, 0.005, 12, true },
        { 0.4,  -3.0, 0.005, 12, true },
        { 271.0, 1.0, 0.020,  8, true },
        {  45.0, 0.0, 0.005,  3, false },   /* too few satellites */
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
            CHECK(ang_err(d.best_heading_deg, cases[k].h) < 0.6f);
            CHECK(d.n_dd == cases[k].nsat - 1);
            /* the EKF must follow a validated fix */
            CHECK(n.valid && n.src == HC_SRC_GNSS);
            CHECK(ang_err(n.heading_true_deg, cases[k].h) < 1.0f);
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
        for (int pass = 0; pass < 2; pass++) {
            float a3[3] = {0, 0, 9.81f}, g3[3] = {0, 0, 0.0f};
            const long long t = 5000000 + 1000000 * (long long)pass;
            hc_solver_imu(a3, g3, 0.01f, t);
            g_now = t;
            hc_solver_gnss(&e1, &e2, 0.0f);
            fixed_ok = hc_solver_diag().fix;
            hdg = hc_solver_diag().best_heading_deg;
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
    CHECK(!isnan(n1.heading_mag_deg));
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

    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
