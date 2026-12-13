/**
 * hc_timebase.h — are two raw-carrier-phase blocks the same physical instant?
 *
 * Double-differencing carrier phase is only meaningful if both receivers sampled
 * the same wavefront at the same instant.  A receiver's own rawx `t_epoch` cannot
 * prove that: on this bench the two modules' navigation time (NAV-POSLLH iTOW)
 * agrees to 0.000 s while their rawx epoch counters sit 2.200 s apart, because
 * each counter starts at that module's own power-on.  Pairing on t_epoch, on
 * arrival order, or with a learned constant offset would double-difference
 * observations taken seconds apart - different satellite positions, different
 * receiver clock states.  So the pairing key is the 1PPS edge each module stamps
 * its own output to, captured locally (GPIO11 / GPIO14, hc_pps.c).
 *
 * Codex review 2026-12-05: these are transport consistency checks, NOT proof
 * of the carrier measurement instant. gnss_rx associates a received block with
 * the most recent PPS; an unknown fixed measurement/output delay can still
 * differ between receivers. The raw-message time semantics remain unverified.
 * The following checks are necessary but not sufficient:
 *  1) the two blocks must be attached to the SAME 1PPS edge (whole-second match,
 *     and the edges themselves within HC_TB_PPS_PAIR_TOL_MS);
 *  2) each receiver's rawx epoch must advance by exactly one second per one of
 *     its own 1PPS edges (hc_tb_note_block()).  Without that, "same second" says
 *     nothing about which physical instant the phases belong to.
 *
 * Codex review 2026-12-05: 800 m/s * 20 ms is 16 METRES, not 16 mm.
 * The existing 20 ms edge gate only rejects gross PPS mismatches; it is not
 * a carrier-phase sampling-error budget. Tightening it alone would not prove
 * simultaneity either. Validate the measurement timestamps against the receiver
 * protocol before treating a passed pair as a proven synchronous observation.
 *
 * Pure C: no ESP-IDF, no FreeRTOS.  Host-testable (host_test/hc_timebase_test.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HC_TB_PPS_PAIR_TOL_MS   20    /* two blocks share an epoch if their 1PPS
                                       * edges are closer than this            */
#define HC_TB_EPOCH_PPS_TOL_MS  5     /* rawx t_epoch step must match the 1PPS
                                       * edge step within this                 */

/** What one receiver contributed for one block. */
typedef struct {
    bool     have_raw;        /* a raw carrier-phase block is on hand      */
    double   t_epoch;         /* that receiver's own epoch stamp (s)       */
    int64_t  arrive_us;       /* esp_timer time the block was read         */
    uint32_t pps_edges;       /* 1PPS edges counted for this antenna       */
    int64_t  pps_edge_us;     /* esp_timer time of its most recent edge    */
    bool     pps_locked;      /* that 1PPS stream is locked (hc_pps)       */
} hc_tb_obs_t;

typedef struct {
    bool         paired;
    const char  *why;
    bool         used_pps;      /* false = fell back to rawx t_epoch (no 1PPS) */
    double       dt_epoch_s;    /* rawx stamp difference: diagnostic only       */
    double       dt_pps_ms;     /* 1PPS edge difference: the pairing key        */
    long         edge_diff;     /* whole 1PPS periods between the two blocks    */
    int          age1_ms, age2_ms;
    double       emit1_ms, emit2_ms;  /* block arrival minus its own PPS edge   */
    bool         lock1, lock2;        /* rawx epoch tracks own 1PPS            */
    uint32_t     lock_ok[2], lock_bad[2];
    double       resid1_ms, resid2_ms;/* last epoch-step vs edge-step residual  */
} hc_tb_diag_t;

/** Forget everything (tests, and 'REINIT GNSS'). */
void hc_tb_reset(void);

/**
 * Called once per receiver every time a rawx block is stored.  Compares the step
 * in that receiver's rawx epoch stamps with the step in its own 1PPS edges and
 * keeps running ok/bad counters.  *resid_ms (optional) gets the latest residual.
 */
void hc_tb_note_block(int ant, const hc_tb_obs_t *cur, double *resid_ms);

/** Has this receiver's rawx epoch base been proven to follow its own 1PPS? */
bool hc_tb_locked(int ant);

/** ok / bad epoch-step checks so far, for the diagnostics. */
void hc_tb_counters(int ant, uint32_t *ok, uint32_t *bad);

/**
 * Decide whether a1's and a2's blocks are simultaneous.  Fills d completely
 * whichever way it decides - a refusal must say exactly why.
 */
bool hc_tb_pair(const hc_tb_obs_t *a, const hc_tb_obs_t *b, int64_t now_us,
                int age_tol_ms, hc_tb_diag_t *d);
