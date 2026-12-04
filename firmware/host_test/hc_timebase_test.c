/**
 * hc_timebase_test.c — the simultaneity decision, host-side.
 *
 * The bench measured both modules' navigation time agreeing to 0.000 s while their
 * rawx epoch counters sat 2.200 s apart. Everything here exists so that class of
 * lie cannot reach the solver again.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hc_timebase.h"

static int fails;

#define CHECK(c)                                                            \
    do {                                                                    \
        if (!(c)) {                                                         \
            printf("FAIL line %d: %s\n", __LINE__, #c);                      \
            fails++;                                                        \
        }                                                                   \
    } while (0)

/* Feed `n` clean epochs to one antenna so its epoch base becomes proven. */
static void prime(int ant, double t0, uint32_t edge0, int64_t base_us, int n)
{
    for (int i = 0; i < n; i++) {
        const hc_tb_obs_t o = {
            .have_raw    = true,
            .t_epoch     = t0 + i,
            .arrive_us   = base_us + (int64_t)i * 1000000,
            .pps_edges   = edge0 + (uint32_t)i,
            .pps_edge_us = base_us - 50000 + (int64_t)i * 1000000,
            .pps_locked  = true,
        };
        hc_tb_note_block(ant, &o, NULL);
    }
}

static hc_tb_obs_t obs(double t_epoch, int64_t arrive_us, uint32_t edges,
                       int64_t edge_us, bool locked)
{
    hc_tb_obs_t o;
    o.have_raw = true;
    o.t_epoch = t_epoch;
    o.arrive_us = arrive_us;
    o.pps_edges = edges;
    o.pps_edge_us = edge_us;
    o.pps_locked = locked;
    return o;
}

int main(void)
{
    hc_tb_diag_t d;
    const int TOL_MS = 150;

    /* ------------------------------------------------ no pulse: never pair */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 12);
    prime(1, 97.8, 10, 200000000, 12);          /* free-running counter, 2.2 s off */
    CHECK(hc_tb_locked(0) && hc_tb_locked(1));
    /* Both receivers report their pulse as not locked (wire off / no edges):
     * matching counters must NOT be enough. */
    hc_tb_obs_t a = obs(111.0, 200012000, 0, 0, false);
    hc_tb_obs_t b = obs(111.0, 200012000, 0, 0, false);
    CHECK(!hc_tb_pair(&a, &b, 200012100, TOL_MS, &d));
    CHECK(strcmp(d.why, "1PPS not locked: rawx t_epoch alone cannot prove simultaneity") == 0);
    CHECK(!d.used_pps);

    /* --------------------------------------------- pulse present: the rule */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 12);
    prime(1, 97.8, 10, 200000000, 12);
    /* Same pulse, 7 us apart (measured bench skew), the receivers' own counters
     * still 2.200 s apart: this PAIRS, because the pulse is the reference. */
    a = obs(111.0, 200012000, 21, 200011000, true);
    b = obs(108.8, 200012100, 21, 200011007, true);
    CHECK(hc_tb_pair(&a, &b, 200012200, TOL_MS, &d));
    CHECK(d.used_pps);
    CHECK(strcmp(d.why, "ok") == 0);
    CHECK(fabs(d.dt_pps_ms + 0.007) < 1e-9);   /* 7000 ns skew, a1 first */
    CHECK(d.edge_diff == 0);
    /* The counter mismatch is reported, not hidden: that is the number the old
     * code refused to pair on and the reason the fix used to be impossible. */
    CHECK(fabs(d.dt_epoch_s - 2.2) < 1e-9);

    /* Edge counters far apart but pulses simultaneous: MUST still pair. The bench
     * is exactly this - a1's pulse wire went in minutes after a2's, so its edge
     * counter is ~100 behind. Deciding on the counters would refuse forever. */
    a = obs(111.0, 200012000, 410, 200011000, true);
    b = obs(108.8, 200012100, 306, 200011007, true);
    CHECK(hc_tb_pair(&a, &b, 200012200, TOL_MS, &d));
    CHECK(d.edge_diff == 104);
    CHECK(strcmp(d.why, "ok") == 0);

    /* Neighbouring second: refuse, even with both pulses locked. */
    a = obs(112.0, 200012000, 411, 201011007, true);   /* exactly one second later */
    b = obs(109.8, 200012100, 307, 200011007, true);
    CHECK(!hc_tb_pair(&a, &b, 200111200, TOL_MS, &d));
    CHECK(strcmp(d.why, "blocks belong to different 1PPS seconds") == 0);
    CHECK(fabs(d.dt_pps_ms - 1000.0) < 1e-6);

    /* Same pulse count but the edges are 90 ms apart (wrong wiring, or one
     * module's pulse not disciplined to GNSS): refuse. */
    a = obs(112.0, 200012000, 22, 200012000, true);
    b = obs(109.8, 200012100, 22, 200012000 + 90000, true);   /* edge 90 ms later */
    CHECK(!hc_tb_pair(&a, &b, 200012200, TOL_MS, &d));
    CHECK(strcmp(d.why, "the two 1PPS edges are further apart than the tolerance") == 0);
    CHECK(fabs(d.dt_pps_ms + 90.0) < 1e-6);

    /* --------------------------------- rawx epochs that drift off their pulse */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 12);
    prime(1, 100.0, 10, 200000000, 12);
    /* a1's epoch counter steps 3 s while its pulse advanced 1 s: the epoch base is
     * not the pulse base, so "same second" proves nothing. */
    const hc_tb_obs_t bad = {
        .have_raw = true, .t_epoch = 114.0, .arrive_us = 200012000,
        .pps_edges = 22, .pps_edge_us = 200011000, .pps_locked = true,
    };
    double resid = 0;
    hc_tb_note_block(0, &bad, &resid);
    CHECK(fabs(resid - 2000.0) < 1.0);         /* 3 s of counter per 1 s of pulse */
    CHECK(!hc_tb_locked(0));                   /* lock broken by the bad step */
    a = obs(114.0, 200012000, 22, 200011000, true);
    b = obs(111.0, 200012100, 22, 200011007, true);
    CHECK(!hc_tb_pair(&a, &b, 200012200, TOL_MS, &d));
    CHECK(strcmp(d.why, "rawx epochs not proven to follow their own 1PPS") == 0);
    CHECK(!d.lock1 && d.lock2);
    CHECK(d.lock_bad[0] >= 1u);

    /* A missing block is not a fault: two pulses, two seconds. */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 10);
    const hc_tb_obs_t skip = {
        .have_raw = true, .t_epoch = 112.0, .arrive_us = 212000000,
        .pps_edges = 22, .pps_edge_us = 211950000, .pps_locked = true,
    };
    hc_tb_note_block(0, &skip, &resid);
    CHECK(fabs(resid) < 1e-9);                 /* 11 s over 11 pulses = no residual */
    CHECK(hc_tb_locked(0));

    /* Staleness is checked before any of this. */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 12);
    prime(1, 100.0, 10, 200000000, 12);
    a = obs(111.0, 200012000, 21, 200011000, true);
    b = obs(111.0, 200012100, 21, 200011007, true);
    CHECK(!hc_tb_pair(&a, &b, 200012000 + 400000, TOL_MS, &d));
    CHECK(strcmp(d.why, "stale epoch (SPEC 5.2 #2)") == 0);

    /* Missing rawx on one side says which side. */
    hc_tb_reset();
    a = obs(111.0, 200012000, 21, 200011000, true);
    b = obs(111.0, 200012000, 21, 200011000, true);
    b.have_raw = false;
    CHECK(!hc_tb_pair(&a, &b, 200012100, TOL_MS, &d));
    CHECK(strcmp(d.why, "ant2 has no rawx block") == 0);

    /* The counters are per antenna - one receiver's broken pulse must not make
     * the other look broken. */
    hc_tb_reset();
    prime(0, 100.0, 10, 200000000, 12);
    uint32_t ok = 0, badn = 0;
    hc_tb_counters(0, &ok, &badn);
    CHECK(ok >= 8u && badn == 0u);
    hc_tb_counters(1, &ok, &badn);
    CHECK(ok == 0u && badn == 0u);

    printf("%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
