/**
 * hc_timebase.c — see hc_timebase.h for why the 1PPS edge, and not the rawx
 * epoch counter, is the pairing key.
 */
#include "hc_timebase.h"

#include <string.h>

#define HC_TB_MAX_ANT      2
#define HC_TB_LOCK_MIN_OK  8     /* epoch steps that must agree before we claim
                                  * the rawx base follows this receiver's 1PPS */

typedef struct {
    bool     have_prev;
    bool     last_good;
    double   t_epoch;
    uint32_t pps_edges;
    uint32_t ok, bad;
    double   resid_ms;
} tb_state_t;

static tb_state_t s[HC_TB_MAX_ANT];

void hc_tb_reset(void)
{
    memset(s, 0, sizeof s);
}

bool hc_tb_locked(int ant)
{
    if (ant < 0 || ant >= HC_TB_MAX_ANT) {
        return false;
    }
    /* A receiver that has never had an epoch step checked cannot be trusted, and
     * the most recent check must have passed: a broken 1PPS wire shows up here
     * long before it corrupts a heading. */
    return s[ant].ok >= HC_TB_LOCK_MIN_OK && s[ant].bad <= s[ant].ok / 10u
           && s[ant].last_good;
}

void hc_tb_counters(int ant, uint32_t *ok, uint32_t *bad)
{
    if (ant < 0 || ant >= HC_TB_MAX_ANT) {
        return;
    }
    if (ok)  *ok  = s[ant].ok;
    if (bad) *bad = s[ant].bad;
}

void hc_tb_note_block(int ant, const hc_tb_obs_t *cur, double *resid_ms)
{
    if (ant < 0 || ant >= HC_TB_MAX_ANT || !cur) {
        return;
    }
    tb_state_t *st = &s[ant];

    if (st->have_prev) {
        const long d_edges = (long)cur->pps_edges - (long)st->pps_edges;
        const double d_t   = cur->t_epoch - st->t_epoch;
        if (d_edges >= 1) {
            /* A missing block is not a fault: two edges and two seconds still
             * agree.  What must never happen is the epoch stamp drifting away
             * from the pulse the module itself generates. */
            const double resid = (d_t - (double)d_edges) * 1000.0;
            if (resid == resid) {          /* NaN guard: never trust a NaN stamp */
                st->resid_ms = resid;
                if (resid >= -(double)HC_TB_EPOCH_PPS_TOL_MS &&
                    resid <=  (double)HC_TB_EPOCH_PPS_TOL_MS) {
                    st->ok++;
                    st->last_good = true;
                } else {
                    st->bad++;
                    st->last_good = false;
                }
            } else {
                st->bad++;
                st->last_good = false;
            }
        }
        /* d_edges == 0: two blocks inside one pulse, nothing learned either way. */
    }

    st->have_prev = true;
    st->t_epoch   = cur->t_epoch;
    st->pps_edges = cur->pps_edges;

    if (resid_ms) {
        *resid_ms = st->resid_ms;
    }
}

bool hc_tb_pair(const hc_tb_obs_t *a, const hc_tb_obs_t *b, int64_t now_us,
                int age_tol_ms, hc_tb_diag_t *d)
{
    hc_tb_diag_t x;
    memset(&x, 0, sizeof x);
    x.why = "no rawx block on hand";

    for (int i = 0; i < HC_TB_MAX_ANT; i++) {
        x.lock_ok[i]  = s[i].ok;
        x.lock_bad[i] = s[i].bad;
    }
    x.resid1_ms = s[0].resid_ms;
    x.resid2_ms = s[1].resid_ms;
    x.lock1 = hc_tb_locked(0);
    x.lock2 = hc_tb_locked(1);

    if (!a || !b || !a->have_raw || !b->have_raw) {
        if (a && b) {
            x.why = a->have_raw ? "ant2 has no rawx block" : "ant1 has no rawx block";
        }
        if (d) *d = x;
        return false;
    }

    x.dt_epoch_s = a->t_epoch - b->t_epoch;
    x.age1_ms = (int)((now_us - a->arrive_us) / 1000);
    x.age2_ms = (int)((now_us - b->arrive_us) / 1000);

    if (x.age1_ms > age_tol_ms || x.age2_ms > age_tol_ms || x.age1_ms < 0 || x.age2_ms < 0) {
        x.why = "stale epoch (SPEC 5.2 #2)";   /* never reuse old observables */
        if (d) *d = x;
        return false;
    }

    x.emit1_ms = (a->pps_edge_us && a->arrive_us >= a->pps_edge_us)
               ? (double)(a->arrive_us - a->pps_edge_us) / 1000.0 : 0.0;
    x.emit2_ms = (b->pps_edge_us && b->arrive_us >= b->pps_edge_us)
               ? (double)(b->arrive_us - b->pps_edge_us) / 1000.0 : 0.0;

    if (a->pps_locked && b->pps_locked && a->pps_edge_us && b->pps_edge_us) {
        x.used_pps  = true;
        x.edge_diff = (long)a->pps_edges - (long)b->pps_edges;
        x.dt_pps_ms = (double)(a->pps_edge_us - b->pps_edge_us) / 1000.0;

        /* The timestamps decide; the counters do NOT. The bench proved why:
         * a1's pulse wire went in minutes after a2's, so its edge counter sits
         * ~100 behind while the pulses themselves are 7 us apart. Two receivers
         * that started counting at different times legitimately have different
         * counts - only the absolute capture time says which instant a block
         * belongs to. */
        if (x.dt_pps_ms > 500.0 || x.dt_pps_ms < -500.0) {
            /* The neighbouring second: a different physical instant, full stop. */
            x.why = "blocks belong to different 1PPS seconds";
        } else if (x.dt_pps_ms > (double)HC_TB_PPS_PAIR_TOL_MS ||
                   x.dt_pps_ms < -(double)HC_TB_PPS_PAIR_TOL_MS) {
            /* Same pulse count but the pulses themselves are far apart: wrong
             * wiring, a module whose pulse is not GPS-locked, or a capture glitch. */
            x.why = "the two 1PPS edges are further apart than the tolerance";
        } else if (!x.lock1 || !x.lock2) {
            x.why = "rawx epochs not proven to follow their own 1PPS";
        } else {
            x.paired = true;
            x.why = "ok";
        }
        if (d) *d = x;
        return x.paired;
    }

    /* No usable 1PPS.  Matching rawx counters are NOT evidence of simultaneity -
     * measured on this bench: iTOW agrees to 0.000 s while the rawx epoch
     * counters sit 2.200 s apart.  Refusing is the only honest answer. */
    x.why = "1PPS not locked: rawx t_epoch alone cannot prove simultaneity";
    if (d) *d = x;
    return false;
}
