/**
 * app_main.c — HybridCompass boot sequence, task topology and console report.
 *
 * Core 1 (SPEC §5.1): gnss1/gnss2 UART parsers, 100 Hz IMU/mag loop,
 *                     baseline solver.
 * Core 0:            NMEA2000 + NMEA0183 transmitters, status LEDs, console.
 *
 * Milestone coverage:
 *   M1 self test    : pin audit, I2C scan, IMU/mag probe, 1PPS capture, LED walk
 *   M2 collector    : dual 0x02 0x57 epoch pairing + double-difference noise
 *   M3 solver       : baseline-constrained mod-1 search (heading + pitch)
 *   M4 fusion       : EKF(heading, gyro bias) + magnetometer + hold + mag cal
 *   M5 buses        : PGN 127250/127257/127251 + HDT/HDM/ROT (Wi-Fi/Web pending)
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>     /* read(STDIN_FILENO): the console REPL */

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"      /* esp_reset_reason(): the brown-out guard */
#include "esp_timer.h"
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "gnss_rx.h"
#include "hc_board.h"
#include "hc_bsp.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_log.h"
#include "hc_ota.h"
#include "hc_capture.h" /* Codex 2026-12-05 */
#include "hc_pps.h"
#include "hc_types.h"
#include "hd_proto.h"
#include "hc_udp.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "imu_mag.h"
#if CONFIG_HC_GNSS_BACKEND_LC29HEA
#include "lc29h_rx.h"
#endif
#include "nav_out.h"
#include "solver.h"

static const char *TAG = "app";

static TaskHandle_t s_task_imu, s_task_solve, s_task_nav;

#define MAG_SETRESET_PERIOD_US  300000000LL  /* manual degauss every 5 min; the part
                                              * also does its own periodic SET (CTR2) */
#define IMU_PERIOD_MS           10           /* 100 Hz */
#define MAG_DECIMATION          5            /* 100 Hz / 5 = 20 Hz mag update */

/* ------------------------------------------------- 100 Hz sensor task (core 1) */
static void task_sensors(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(IMU_PERIOD_MS);
    float acc[3], gyr[3], mag[3];
    int64_t last_setreset = esp_timer_get_time();
    int64_t last_sens_retry = esp_timer_get_time();
    int64_t last_loop_us = esp_timer_get_time();
    int div = 0;
    bool imu_dirty = false, mag_dirty = false;
    bool missing_warned = false;

    for (;;) {
        vTaskDelayUntil(&last, period);
        const int64_t now = esp_timer_get_time();
        /* Use the real elapsed time, not a hard-coded 10 ms: when I2C or a
         * recovery pass slips a tick, fixed dt under-integrates the gyro
         * (measured 2-3% heading rate loss at 100 deg/s on 2026-12-31). */
        float dt = (float)(now - last_loop_us) * 1.0e-6f;
        last_loop_us = now;
        if (!(dt > 0.0f) || dt > 0.1f) {
            dt = (float)IMU_PERIOD_MS * 0.001f;
        }

        /* Reads first: any failure marks that single sensor dirty. */
        if (hc_imu_read(acc, gyr) == ESP_OK) {
            hc_solver_imu(acc, gyr, dt, now);
        } else {
            imu_dirty = true;
            hc_solver_invalidate_imu();      /* SPEC §5.2 #2 */
        }

        if (++div >= MAG_DECIMATION) {
            div = 0;
            if (hc_mag_read(mag) == ESP_OK) {
                if (g_cfg.cal_running) {
                    hc_magcal_extend(mag);
                }
                hc_solver_mag(mag, now);
            } else {
                mag_dirty = true;
            }
        }

        const hc_sensor_stat_t *st = hc_sensors_status();
        const float mag_sum = fabsf(st->mag_last[0]) + fabsf(st->mag_last[1]) +
                              fabsf(st->mag_last[2]);
        const bool mag_dead = st->mag_present && mag_sum < 5.0f;   /* |B| < 5 uT is impossible */
        if (st->kind == HC_IMU_NONE) {
            imu_dirty = true;
        }
        if (!st->mag_present || mag_dead) {
            mag_dirty = true;
        }

        /* Self-recovering bring-up: re-probe/re-configure ONLY the missing or
         * failed half every 5 s.  The previous code treated "magnetometer
         * answered" as the whole 9-axis chain being ready, so a missing IMU
         * stayed dead forever until a manual REINIT SENS; and re-initializing
         * the whole chain reset the counters, retriggering the loop. */
        if ((imu_dirty || mag_dirty) && now - last_sens_retry >= 5000000LL) {
            last_sens_retry = now;
            bool recovered = false;
            if (imu_dirty && hc_imu_reprobe() == ESP_OK) {
                imu_dirty = false;
                recovered = true;
            }
            if (mag_dirty && hc_mag_reprobe() == ESP_OK) {
                mag_dirty = false;
                recovered = true;
            }
            st = hc_sensors_status();
            if (recovered) {
                missing_warned = false;
                ESP_LOGI(TAG, "9-axis recovery: IMU=%s | MAG=%s",
                         st->kind != HC_IMU_NONE ? st->whoami_txt : "none",
                         st->mag_present ? "MMC5983MA" : "none");
            } else if ((st->kind == HC_IMU_NONE || !st->mag_present) && !missing_warned) {
                missing_warned = true;
                ESP_LOGW(TAG, "9-axis chain incomplete (IMU=%s MAG=%s) - retrying the "
                              "missing part every 5 s",
                         st->kind != HC_IMU_NONE ? st->whoami_txt : "none",
                         st->mag_present ? "MMC5983MA" : "none");
            }
        }

        if (now - last_setreset > MAG_SETRESET_PERIOD_US) {
            last_setreset = now;
            hc_mag_set_reset();
        }

        /* GPIO0 long press = start/finish the 3-D ellipsoid calibration */
        if (hc_bsp_key_poll() == HC_KEY_LONG) {
            if (!g_cfg.cal_running) {
                hc_magcal_begin();
            } else {
                hc_magcal_finish();
            }
        }
    }
}

/* --------------------------------------------------- baseline solver task (core 1) */
static void task_solver(void *arg)
{
    (void)arg;
#if CONFIG_HC_GNSS_BACKEND_LC29HEA
    int64_t solved_stamp_us = 0;
    int64_t no_fix_since_us = 0;
    int64_t last_attempt_us = 0;
    int attempts = 0;
    bool had_pos = false;
    double last_lat = 0.0, last_lon = 0.0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        const int64_t now = esp_timer_get_time();
        hc_ext_heading_t h;
        int ant = -1;
        const bool have = hc_lc29h_heading(&h, &ant, HC_GNSS_MAX_AGE_MS);
        if (have && h.stamp_us != solved_stamp_us) {
            solved_stamp_us = h.stamp_us;
            hc_solver_ext_heading(&h);
        }

        /* P0-3: if heading stays unfixed while the receiver has a fixed,
         * stationary position, re-send the LC29H init commands (max 2 tries,
         * 30 s apart).  This cannot force a real RTK fix through multipath,
         * but it recovers a module left in a bad state after high-rate turns. */
        const bool fixed = have && h.fixed;
        if (fixed) {
            no_fix_since_us = 0;
            last_attempt_us = 0;
            attempts = 0;
        } else {
            if (no_fix_since_us == 0) {
                no_fix_since_us = now;
            }
            hd_pos_t p;
            if (hc_gnss_position(0, &p, 3000, NULL)) {
                if (had_pos) {
                    const double dlat = (p.lat_deg - last_lat) * 111320.0;
                    const double dlon = (p.lon_deg - last_lon) * 111320.0 *
                                        cosf((float)(p.lat_deg * 0.01745329252));
                    if (dlat * dlat + dlon * dlon > 25.0) {  /* moved >5 m */
                        no_fix_since_us = now;
                        attempts = 0;
                        last_attempt_us = 0;
                    }
                }
                last_lat = p.lat_deg;
                last_lon = p.lon_deg;
                had_pos = true;
            } else {
                had_pos = false;
            }
            if (attempts < 2 && now - no_fix_since_us > 30000000LL &&
                now - last_attempt_us > 30000000LL) {
                attempts++;
                last_attempt_us = now;
                const int a = (ant >= 0) ? ant : 0;
                if (attempts == 2) {
                    ESP_LOGW(TAG, "GNSS heading still unfixed >30 s - pulsing hardware "
                                  "RESET_N and re-sending init (attempt %d/2)", attempts);
                    (void)hc_gnss_hw_reset();
                } else {
                    ESP_LOGW(TAG, "GNSS heading unfixed >30 s at a fixed position - re-sending "
                                  "LC29H init commands on ANT%d (attempt %d/2)", a + 1, attempts);
                }
                hc_gnss_enable_stream(a, true);
            }
        }
    }
#else
    double solved_t = -1.0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        /* static, not on the stack: one hc_epoch_t is ~5 kB with 64 channels and
         * 64 space vehicles, which overruns a task stack.  Single user per task,
         * so static storage is safe here. */
        static hc_epoch_t e1, e2;
        double dt = 0.0;
        if (!hc_gnss_pair(&e1, &e2, &dt, HC_GNSS_MAX_AGE_MS)) {
            continue;
        }
        if (e1.t_epoch == solved_t) {
            continue;                      /* already solved this epoch */
        }
        solved_t = e1.t_epoch;
        hc_solver_gnss(&e1, &e2, (float)dt);
    }
#endif
}

/* ------------------------------------------------------ output + status (core 0) */
static void task_navout(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(1000 / CONFIG_HC_HDT_RATE_HZ);
    int tick = 0;
    int led_blink = 0;

    for (;;) {
        vTaskDelayUntil(&last, period);
        tick++;
        led_blink ^= 1;

        const hc_nav_t nav = hc_solver_nav();

        /* Keep the 0183 RX ring drained (and answer bench commands on it) even when
         * the transmitter has nothing legal to say. */
        hc_nmea0183_poll();

        hc_nmea0183_tick(&nav);
        hc_n2k_tick(&nav, (tick % CONFIG_HC_HDT_RATE_HZ) == 0);

        /* status LEDs (SPEC §2.2: blue = RTK fix, amber = heading output live) */
        if (nav.gnss_fix) {
            hc_bsp_led_rtk(true);
        } else {
            hc_bsp_led_rtk(nav.src == HC_SRC_EKF && led_blink);
        }
        hc_bsp_led_hdg(nav.valid);

        /* 1 Hz: latitude/longitude for the RS-422 port, from the aft antenna.
         * Its own NMEA sentence is passed straight through if it ever produces one;
         * this receiver firmware does not (it NAKs enabling NMEA output), so the
         * sentence is built here from the binary NAV-POSLLH fix. No fix, no
         * position sentence - a stale coordinate is worse than none. */
        if ((tick % CONFIG_HC_HDT_RATE_HZ) == 0) {
            char gga[HC_MAX_SENT_LEN];
            if (hc_gnss_last_gga(0, gga, sizeof gga) ||
                hc_gnss_gga(0, gga, sizeof gga) ||
                hc_gnss_last_gga(1, gga, sizeof gga) ||
                hc_gnss_gga(1, gga, sizeof gga)) {
                hc_nmea0183_set_gga(gga);
            } else {
                hc_nmea0183_set_gga(NULL);
            }
        }
    }
}

/* --------------------------------------------------------------- boot / report */
/* Radio role, spelled the same way in the log as in the 'IP' / 'WIFI' replies. */
static const char *wmode_name(int m)
{
    return (m == HC_WIFI_STA) ? "STA" : (m == HC_WIFI_AP) ? "AP" : "OFF";
}

#if CONFIG_HC_CMD_ENABLE_CONSOLE
/* The command path that needs no network: a line typed into the same terminal that
 * shows the logs, answered on it. The bench case it exists for is a stranded device -
 * a soft-AP-role box is by definition not on the office LAN, so the UDP command port
 * is unreachable and the only wire left is USB. Rebuilding to change a role is worse
 * than that: the role lives in NVS, and NVS wins over sdkconfig defaults, so a new
 * build would not even change it. Same interpreter as UDP/Web, so grammar, argument
 * clamping and the safety gates cannot diverge per transport.
 *
 * The console VFS hands us raw characters with no echo, so the line is assembled here
 * and echoed by hand. */
static void task_cmd_console(void *arg)
{
    static char line[128];
    static char rep[HC_CMD_REPLY_MAX];
    size_t n = 0;
    (void)arg;

    fputs("\r\nHC console - type a command and press Enter (HELP lists them; "
          "WIFI MODE=STA|AP|OFF, IP, NET, STAT, SET <K>=<V>, GET <K>)\r\nHC> ", stdout);
    fflush(stdout);

    for (;;) {
        char c;
        const ssize_t r = read(STDIN_FILENO, &c, 1);
        if (r <= 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (c == '\r' || c == '\n') {
            line[n] = '\0';
            if (n > 0) {
                /* Codex 2026-12-05: drain up to one queue per USB request.
                 * The console emits a single prompt after the whole batch. */
                if (!strcmp(line, "RAWLOG BATCH")) {
                    for (int i = 0; i < 32; i++) {
                        const int w = hc_capture_command("READ", rep, sizeof rep);
                        fwrite(rep, 1, (size_t)w, stdout);
                        if (strncmp(rep, "RAW1 ", 5) != 0) { break; }
                    }
                } else {
                    const int w = hc_cmd_exec(line, rep, sizeof rep);
                    fwrite(rep, 1, (size_t)w, stdout);
                }
            }
            n = 0;
            fputs("\r\nHC> ", stdout);
            fflush(stdout);
            continue;
        }
        if (c == 0x08 || c == 0x7f) {              /* backspace, if the terminal sends it */
            if (n > 0) {
                n--;
                fputs("\b \b", stdout);
                fflush(stdout);
            }
            continue;
        }
        if (c == 0x03 || c == 0x1b) {              /* ^C / ESC: throw the line away */
            n = 0;
            fputs(" ^C\r\nHC> ", stdout);
            fflush(stdout);
            continue;
        }
        if (c >= 0x20 && c < 0x7f && n + 1u < sizeof line) {
            line[n++] = c;
            fputc(c, stdout);
            fflush(stdout);
        }
    }
}
#endif

static void print_status(void)
{
    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();
    const hc_pps_stat_t *p1 = hc_pps_status(0);
    const hc_pps_stat_t *p2 = hc_pps_status(1);
    const hc_sensor_stat_t *s = hc_sensors_status();
    float vin = 0.0f;
    const bool have_vin = hc_bsp_read_vin(&vin);

    ESP_LOGI(TAG, "PPS: a1 %s edges=%u jit=%ld ns | a2 %s edges=%u jit=%ld ns | skew=%ld ns",
             p1->locked ? "LOCK" : "free", (unsigned)p1->n_edges,
             (long)p1->jitter_ns, p2->locked ? "LOCK" : "free",
             (unsigned)p2->n_edges, (long)p2->jitter_ns, (long)p1->skew_ns);
    ESP_LOGI(TAG, "GNSS bus: a1 %.1f kB/s = %d%% of %d bps | a2 %.1f kB/s = %d%% of %d bps "
                  "(the 0183 output line, not this one, is the tight one)"
                  " || GNSS: a1 rx=%u B raw=%u geo=%u nmea=%u ckerr=%u drop=%u"
                  " | a2 rx=%u B raw=%u geo=%u nmea=%u ckerr=%u drop=%u",
             (double)g_gnss[0].bus_kbps, g_gnss[0].bus_pct,
             (int)CONFIG_HC_GNSS_BAUD,
             (double)g_gnss[1].bus_kbps, g_gnss[1].bus_pct,
             (int)CONFIG_HC_GNSS_BAUD,
             (unsigned)g_gnss[0].n_bytes, (unsigned)g_gnss[0].n_raw, (unsigned)g_gnss[0].n_geo,
             (unsigned)g_gnss[0].n_nmea, (unsigned)g_gnss[0].n_ckerr,
             (unsigned)(g_gnss[0].rx.n_lenerr + g_gnss[0].rx.n_over),
             (unsigned)g_gnss[1].n_bytes, (unsigned)g_gnss[1].n_raw, (unsigned)g_gnss[1].n_geo,
             (unsigned)g_gnss[1].n_nmea, (unsigned)g_gnss[1].n_ckerr,
             (unsigned)(g_gnss[1].rx.n_lenerr + g_gnss[1].rx.n_over));
    {
        /* What the receivers are actually holding: raw channels, SVINFO space
         * vehicles and the strongest C/N0.  0/0 with the antenna connected
         * means RF, not the link. */
        static hc_epoch_t se[2];          /* static: ~10 kB, see task_solver */
        int ch[2] = { -1, -1 }, sv[2] = { -1, -1 };
        unsigned snr[2] = { 0, 0 };
        for (int a = 0; a < 2; a++) {
            if (!hc_gnss_snapshot(a, &se[a])) {
                continue;
            }
            ch[a] = se[a].nchan;
            sv[a] = se[a].ngeo;
            /* SNR fields use 255 (and friends) for "not measured"; ignoring the
             * silly range keeps "best C/N0" meaningful. */
            for (int i = 0; i < se[a].nchan; i++) {
                const unsigned s = se[a].chan[i].snr;
                if (s <= 63u && s > snr[a]) {
                    snr[a] = s;
                }
            }
            for (int i = 0; i < se[a].ngeo; i++) {
                const unsigned s = se[a].geo[i].cno;
                if (s <= 63u && s > snr[a]) {
                    snr[a] = s;
                }
            }
        }
        ESP_LOGI(TAG, "TRACK: a1 %d raw-ch / %d sv | a2 %d raw-ch / %d sv | best C/N0 %u / %u dB-Hz",
                 ch[0], sv[0], ch[1], sv[1], snr[0], snr[1]);

        /* Where the boat is, from each receiver's own fix. Reported apart from the
         * heading: a position does not depend on the heading chain being legal, and
         * an antenna that stopped answering shows up here as a missing fix. */
        {
            hd_pos_t p0, p1;
            int age0 = 0, age1 = 0;
            const bool h0 = hc_gnss_position(0, &p0, 0, &age0);
            const bool h1 = hc_gnss_position(1, &p1, 0, &age1);
            if (h0 || h1) {
                ESP_LOGI(TAG, "POS: a1 %.6f%c %.6f%c MSL %.1f m (+-%.1f m, %d ms) |"
                              " a2 %.6f%c %.6f%c MSL %.1f m (+-%.1f m, %d ms)",
                         h0 ? fabs(p0.lat_deg) : 0.0, (h0 && p0.lat_deg < 0.0) ? 'S' : 'N',
                         h0 ? fabs(p0.lon_deg) : 0.0, (h0 && p0.lon_deg < 0.0) ? 'W' : 'E',
                         h0 ? (double)p0.hmsl_m : 0.0, h0 ? (double)p0.hacc_m : 0.0, age0,
                         h1 ? fabs(p1.lat_deg) : 0.0, (h1 && p1.lat_deg < 0.0) ? 'S' : 'N',
                         h1 ? fabs(p1.lon_deg) : 0.0, (h1 && p1.lon_deg < 0.0) ? 'W' : 'E',
                         h1 ? (double)p1.hmsl_m : 0.0, h1 ? (double)p1.hacc_m : 0.0, age1);
            } else {
                ESP_LOGW(TAG, "POS: no position fix from either receiver yet");
            }
            /* Time-base cross-check: does each receiver's rawx epoch stamp agree
             * with its OWN navigation time (POSLLH iTOW)?  If both receivers are
             * self-consistent but their rawx epochs differ, the offset is delivery
             * latency inside one module, not a clock error - and then epochs may be
             * paired by VALUE across the delay.  If a receiver disagrees with
             * itself, its epoch stamp is untrustworthy and pairing by value would
             * be differencing observations taken at different times. */
            if (h0 && h1) {
                /* Two different clocks are in play:
                 *  - the NAV time each receiver uses for its fix (POSLLH iTOW),
                 *  - the epoch stamp on its raw carrier-phase measurement.
                 * If the nav times agree but the rawx epochs do not, the rawx epoch
                 * base is per-receiver (free running, latched at that module's own
                 * start-up) and NO software trick can line the two up: the phases
                 * were measured at different instants. That is what the 1PPS lines
                 * are for, and pairing by arrival order instead would difference
                 * observations taken seconds apart. */
                hc_pair_diag_t pd;
                hc_gnss_pair_diag(&pd);
                const double it0 = (double)p0.itow_ms / 1000.0;
                const double it1 = (double)p1.itow_ms / 1000.0;
                ESP_LOGI(TAG, "TIME: nav time a1 %.3f s  a2 %.3f s  agree to %+.3f s"
                              " | rawx epochs %+.3f s apart%s",
                         it0, it1, it1 - it0, pd.dt_s,
                         (fabs(pd.dt_s) > 0.005 && fabs(it1 - it0) < 0.005)
                           ? "  -> rawx epoch base is per-receiver: wire the 1PPS"
                             " lines (GPIO11/14) or both receivers must be time-synced"
                           : "");
            }
        }
    }
#if CONFIG_HC_GNSS_BACKEND_LC29HEA
    {
        hc_ext_heading_t h;
        int ant = -1;
        if (hc_lc29h_heading(&h, &ant, 5000)) {
            const int age_ms = (int)((esp_timer_get_time() - h.stamp_us) / 1000LL);
            ESP_LOGI(TAG, "LC29H: ant%d %s qual=%u -> %s | hdg=%.2f deg pitch=%.2f deg "
                          "bl=%.3f m acc=%.2f deg sv=%u (%d ms ago)",
                     ant + 1, h.from_tar ? "$PQTMTAR" : "$xxHDT",
                     (unsigned)h.quality, h.fixed ? "FIX" : "float/unfixed",
                     (double)h.heading_deg, (double)h.pitch_deg,
                     (double)h.baseline_m, (double)h.acc_heading_deg,
                     (unsigned)h.used_sv, age_ms);
        } else {
            ESP_LOGI(TAG, "LC29H: waiting for $PQTMTAR / $xxHDT (a1 nmea=%u ckerr=%u | a2 nmea=%u ckerr=%u)",
                     (unsigned)g_gnss[0].n_nmea, (unsigned)g_gnss[0].n_ckerr,
                     (unsigned)g_gnss[1].n_nmea, (unsigned)g_gnss[1].n_ckerr);
        }
    }
#else
    {   /* Which gate stopped the solve, printed before the solve result: a NaN
         * heading is only interpretable if you know whether the two receivers
         * ever produced a common epoch to difference. */
        hc_pair_diag_t pd;
        hc_gnss_pair_diag(&pd);
        ESP_LOGI(TAG, "PAIR: a1 t=%.3f ch=%d age=%d ms | a2 t=%.3f ch=%d age=%d ms"
                      " | dt_epoch=%+.1f ms -> %s (%lu epoch pairs / %lu refused)",
                 pd.t1, pd.n_chan1, pd.age1_ms, pd.t2, pd.n_chan2, pd.age2_ms,
                 (double)(pd.dt_s * 1000.0), pd.why,
                 (unsigned long)pd.n_ok, (unsigned long)pd.n_fail);
        /* The same decision seen through the 1PPS, which is the only evidence
         * that counts: which pulse each block followed, how far apart those
         * pulses were, and whether each receiver's epoch base has been shown to
         * walk with its own pulse. */
        ESP_LOGI(TAG, "TB:   key=%s | a1 pulse #%lu (block %+.0f ms after it)"
                      " | a2 pulse #%lu (%+.0f ms) | dpps=%+.3f ms edge_diff=%ld",
                 pd.used_pps ? "1PPS" : "none (refused)",
                 (unsigned long)pd.pps_edges1, (double)pd.emit1_ms,
                 (unsigned long)pd.pps_edges2, (double)pd.emit2_ms,
                 (double)pd.dt_pps_ms, pd.edge_diff);
        ESP_LOGI(TAG, "TB:   epoch base a1 %s %lu ok / %lu bad (resid %+.1f ms)"
                      " | a2 %s %lu ok / %lu bad (resid %+.1f ms)",
                 pd.lock1 ? "follows 1PPS" : "NOT locked",
                 (unsigned long)pd.lock_ok1, (unsigned long)pd.lock_bad1,
                 (double)pd.resid1_ms,
                 pd.lock2 ? "follows 1PPS" : "NOT locked",
                 (unsigned long)pd.lock_ok2, (unsigned long)pd.lock_bad2,
                 (double)pd.resid2_ms);
    }
    ESP_LOGI(TAG, "SOLVE: nsat=%d ndd=%d rms=%.4f cyc (2nd %.4f @ %.0f deg) -> %s | "
                  "baseline search: hdg=%.2f pitch=%.2f (%d evals) | "
                  "ch funnel: %d raw -> %d snr/lock -> %d paired -> %d look-angle -> %d above mask "
                  "-> %d inlier(s) after residual rejection (%d dropped), worst residual %.3f cyc",
             d.n_sat, d.n_dd, (double)d.rms_cycles, (double)d.second_rms_cycles,
             (double)d.second_sep_deg, d.fix ? "FIX" : "float",
             (double)d.best_heading_deg, (double)d.best_pitch_deg, d.n_eval,
             d.n_chan_in, d.n_snr_ok, d.n_pair_ok, d.n_geo_ok, d.n_elev_ok,
             d.n_inlier, d.n_outlier, (double)d.worst_res_cycles);
    ESP_LOGI(TAG, "DD noise sigma = %.4f cycle (zero-baseline target < 0.020) over %lu samples",
             (double)d.dd_sigma_cycles, (unsigned long)d.dd_sigma_n);
#endif
    ESP_LOGI(TAG, "NAV: hdg_true=%7.2f hdg_mag=%7.2f rot=%+.3f deg/s roll=%+.1f pitch=%+.1f src=%s%s%s",
             (double)n.heading_true_deg, (double)n.heading_mag_deg,
             (double)(n.rot_rads * HC_RAD2DEG), (double)n.roll_deg, (double)n.pitch_deg,
             (n.src == HC_SRC_GNSS) ? "GNSS" :
             (n.src == HC_SRC_MAG)  ? "MAG"  :
             (n.src == HC_SRC_EKF)  ? "HOLD" : "NONE",
             n.valid ? "" : "  [OUTPUT SUPPRESSED]",
             have_vin ? "" : "  [no VIN]");
    /* Sensor health is printed whether or not the boat-supply tap exists: on the
     * dev bench VIN is not wired at all, and this is the line that proves the
     * 9-axis module is alive. */
    ESP_LOGI(TAG, "SENS: IMU %s | MAG %s |B|=%.1f uT (%+.1f/%+.1f/%+.1f) T=%.1f C "
                  "setreset=%lu | read errors imu=%lu mag=%lu",
             s->whoami_txt[0] ? s->whoami_txt : "none",
             s->mag_present ? "MMC5983MA" : "none",
             (double)sqrtf(s->mag_last[0] * s->mag_last[0] +
                           s->mag_last[1] * s->mag_last[1] +
                           s->mag_last[2] * s->mag_last[2]),
             (double)s->mag_last[0], (double)s->mag_last[1], (double)s->mag_last[2],
             (double)s->mag_temp_c,
             (unsigned long)s->n_setreset,
             (unsigned long)s->n_imu_read_err, (unsigned long)s->n_mag_read_err);
    /* SET/RESET split: `field` is what survived a bridge reversal, `bridge` is what
     * did not. If `bridge` is the big one, the reading was the sensor's own error
     * and subtracting it is legitimate. If `field` is the big one, 150 uT is really
     * sitting next to the chip and calibration must not be used to hide it. */
    if (s->bridge_valid) {
        ESP_LOGI(TAG, "MAG SET/RESET: field %+.1f/%+.1f/%+.1f uT | bridge offset"
                      " %+.1f/%+.1f/%+.1f uT",
                 (double)s->bdiff_uT[0], (double)s->bdiff_uT[1], (double)s->bdiff_uT[2],
                 (double)s->bridge_off_uT[0], (double)s->bridge_off_uT[1],
                 (double)s->bridge_off_uT[2]);
    }
    /* What the magnetometer itself thinks, independent of whether the safety
     * gates accept it. Uncalibrated or disturbed readings are printed anyway -
     * labelled, never published. */
    ESP_LOGI(TAG, "MAGHDG: raw %6.2f deg | calibrated %6.2f deg (%s) - "
                  "diagnostic only, output path decides separately",
             (double)d.mag_heading_raw_deg, (double)d.mag_heading_cal_deg,
             d.mag_calibrated ? "calibrated" : "NOT CALIBRATED");
    /* Bench alignment aid: carrier-phase heading and compass heading on one line,
     * in the same (true) frame, with their difference. Rotate the 9-axis module
     * until the difference shrinks; whatever is left is mounting error and goes
     * into the config (yaw -> HC_HEADING_OFFSET_TENTHS, tilt ->
     * HC_MOUNT_PITCH_TENTHS) or into the mechanical fix. */
    {
        const bool have_fix = isfinite(d.accepted_fix_deg);
        const float g_hdg = have_fix ? d.accepted_fix_deg : d.best_heading_deg;
        const bool use_cal = isfinite(d.mag_heading_cal_deg);
        const float mag_mag = use_cal ? d.mag_heading_cal_deg : d.mag_heading_raw_deg;
        if (isfinite(g_hdg) && isfinite(mag_mag)) {
            const float mag_true = hc_wrap360f(mag_mag + g_cfg.declination_deg);
            const float diff = hc_wrap180f(g_hdg - mag_true);
            ESP_LOGI(TAG, "ALIGN: GNSS baseline %7.2f deg true (%s, %d ms old)"
                          " | compass %7.2f deg mag = %7.2f deg true (dec %+.1f, %d ms old, %s)"
                          " | GNSS - compass = %+.1f deg%s",
                     (double)g_hdg, have_fix ? "accepted fix" : "best candidate",
                     d.gnss_age_ms,
                     (double)mag_mag, (double)mag_true,
                     (double)g_cfg.declination_deg, d.mag_age_ms,
                     use_cal ? "calibrated" : "raw", (double)diff,
                     (have_fix && fabsf(diff) < 10.0f) ? "  <- close enough to align by" : "");
            if (fabsf(diff) > 2.0f && have_fix) {
                /* Suggest the TOTAL MYAW, not the delta: once MYAW is non-zero,
                 * printing -diff as the new value would undo the existing yaw. */
                const float new_yaw = hc_wrap360f(g_cfg.mag_yaw_deg - diff);
                ESP_LOGW(TAG, "ALIGN: compass is %+.1f deg from reference; rotate the module or "
                              "set CONFIG_HC_MAG_YAW_TENTHS=%d (NVS 'myaw'=%+.1f, current=%+.1f)",
                         (double)(-diff), (int)lroundf(new_yaw * 10.0f), (double)new_yaw,
                         (double)g_cfg.mag_yaw_deg);
            }
        } else {
            ESP_LOGI(TAG, "ALIGN: waiting for both headings (GNSS %s, compass %s)",
                     isfinite(g_hdg) ? "ok" : "no usable carrier-phase heading yet",
                     isfinite(mag_mag) ? "ok" : "no magnetometer data");
        }
    }
    const uint32_t w_imu = (uint32_t)(s_task_imu  ? uxTaskGetStackHighWaterMark(s_task_imu)  : 0);
    const uint32_t w_sol = (uint32_t)(s_task_solve ? uxTaskGetStackHighWaterMark(s_task_solve) : 0);
    const uint32_t w_nav = (uint32_t)(s_task_nav   ? uxTaskGetStackHighWaterMark(s_task_nav)   : 0);
    uint32_t wmin = w_imu ? w_imu : 0xFFFFFFFFu;
    if (w_sol && w_sol < wmin) {
        wmin = w_sol;
    }
    if (w_nav && w_nav < wmin) {
        wmin = w_nav;
    }
    hc_udp_report_stacks(wmin == 0xFFFFFFFFu ? 0u : wmin);

    const uint32_t nfree = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    hc_wifi_stat_t ws;
    hc_wifi_status(&ws);
    ESP_LOGI(TAG, "NET: role=%s running=%s ip=%s ch=%d rssi=%d ap_cli=%d | udp push %s -> %s:%u @%u Hz "
                  "(%lu pkts, %lu B) | cmd udp/%u (%lu) | web %s:%u | internal heap %u kB",
             wmode_name(hc_cfg_wifi_role()), wmode_name(ws.mode), ws.ip, ws.channel, ws.rssi, ws.ap_clients,
             hc_udp_tlm_running() ? "on" : "off",
             g_cfg.tlm_host[0] ? g_cfg.tlm_host
                               : ((ws.mode == HC_WIFI_AP) ? "auto-ap" : "-"),
             (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz,
             (unsigned long)hc_udp_tx_packets(), (unsigned long)hc_udp_tx_bytes(),
             (unsigned)g_cfg.cmd_port,
             (unsigned long)hc_udp_cmd_count(), hc_web_running() ? "on" : "off",
             (unsigned)g_cfg.web_port, (unsigned)(nfree / 1024u));
    ESP_LOGI(TAG, "BUSY: N2K tx=%lu err=%lu | 0183 tx=%lu%s | stack free imu=%u solve=%u nav=%u words",
             (unsigned long)hc_n2k_tx_frames(), (unsigned long)hc_n2k_tx_errors(),
             (unsigned long)hc_nmea0183_tx_lines(),
             have_vin ? "" : " | VIN telemetry disabled",
             (unsigned)w_imu, (unsigned)w_sol, (unsigned)w_nav);
    if (have_vin) {
        ESP_LOGI(TAG, "SUPPLY: %.2f V", (double)vin);
        static bool warned_low;
        if (vin < 1.0f && !warned_low) {
            warned_low = true;
            ESP_LOGE(TAG, "VIN reads %.2f V (floating or absent): if +3V3_SENS is derived "
                          "from VIN the IMU/magnetometer are browned out - connect boat "
                          "power, or the I2C addresses will disappear/reappear randomly", (double)vin);
        } else if (vin > 5.0f) {
            warned_low = false;
        }
    }
}

void app_main(void)
{
    /* The console is the native USB-Serial-JTAG CDC: after a reset Windows needs
     * a few seconds to re-attach the COM port, so a host-side capture otherwise
     * loses the whole boot-time self-test.  Set HC_BOOT_LOG_DELAY_MS to 0 for a
     * production build. */
    if (CONFIG_HC_BOOT_LOG_DELAY_MS > 0) {
        vTaskDelay(pdMS_TO_TICKS(CONFIG_HC_BOOT_LOG_DELAY_MS));
    }

    /* Mirror every ESP_LOG line into the RAM ring first: 'LOG' and the Web
     * Logs panel then cover the whole session, which is the point - the USB
     * serial cable should no longer be required to debug this device. */
    hc_log_capture_init(CONFIG_HC_LOG_RING_KB);

    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, " HybridCompass firmware — ESP32-S3-WROOM-1-N16R8");
    /* Kconfig defaults only: this banner is printed before hc_cfg_load(), so
     * g_cfg is still zeroed here - printing it showed "NMEA0183=0 baud" while the
     * port came up at 115200 a second later. What this boot actually uses is
     * logged right after the NVS load below. */
    ESP_LOGI(TAG, " baseline=%d mm  N2K SA=%d  NMEA0183=%lu bit/s (Kconfig defaults)",
             CONFIG_HC_BASELINE_MM, CONFIG_HC_N2K_SRC_ADDR,
             (unsigned long)CONFIG_HC_NMEA0183_BAUD);
    ESP_LOGI(TAG, "=========================================================");

    hc_bsp_log_system_info();

    /* ---------------- M1 self test ---------------- */
    const int pin_err = hc_bsp_pin_audit();
    const int ang_err = hc_angles_selftest();
    const int hd_err  = hd_selftest();
    ESP_LOGI(TAG, "self test: pins=%d angle-math=%d HD-frames=%d (0 = PASS)",
             pin_err, ang_err, hd_err);
    if (hd_err) {
        ESP_LOGE(TAG, "HD frame encoder does NOT reproduce SPEC §3.2 hex vectors — "
                      "the receiver will not be configured!");
    }
    if (pin_err) {
        ESP_LOGE(TAG, "GPIO map illegal — halting to protect PSRAM/boot strapping");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    hc_cfg_load();
    /* The effective configuration, i.e. what NVS overrode: worth one line, because
     * 'SET ...' from the console changes these without any rebuild and the banner
     * above cannot show them. */
    ESP_LOGI(TAG, " config from NVS: baseline=%d mm  N2K SA=%d  NMEA0183=%lu bit/s  "
                  "declination=%.1f deg",
             CONFIG_HC_BASELINE_MM, (int)g_cfg.n2k_src_addr,
             (unsigned long)g_cfg.nmea0183_baud, (double)g_cfg.declination_deg);
    hc_bsp_init();
    hc_bsp_adc_init();

    /* ---------------- sensors ---------------- */
    ESP_ERROR_CHECK(hc_i2c_bus_init());
    hc_sensor_stat_t sstat;
    const esp_err_t sens_err = hc_sensors_init(&sstat);
    if (sens_err != ESP_OK) {
        ESP_LOGW(TAG, "sensor bring-up incomplete (%s): the sensor task will keep "
                      "re-probing the missing part every 5 s", esp_err_to_name(sens_err));
    } else if (sstat.kind == HC_IMU_NONE || !sstat.mag_present) {
        ESP_LOGW(TAG, "sensor bring-up PARTIAL: IMU=%s MAG=%s - the sensor task will "
                      "re-probe the missing part every 5 s",
                 sstat.kind != HC_IMU_NONE ? sstat.whoami_txt : "none",
                 sstat.mag_present ? "MMC5983MA" : "none");
    }
    hc_mag_reg_dump();

    /* ---------------- time base ---------------- */
    if (hc_pps_init() != ESP_OK) {
        ESP_LOGE(TAG, "1PPS capture failed — epoch pairing falls back to t_epoch only");
    }

    /* ---------------- solvers + receivers ---------------- */
    hc_solver_init();
    /* Codex 2026-12-05: optional diagnostic failure must not halt navigation. */
    if (hc_capture_init() != ESP_OK) { ESP_LOGW(TAG, "raw capture unavailable"); }
    ESP_ERROR_CHECK(hc_gnss_start(0));
    ESP_ERROR_CHECK(hc_gnss_start(1));

    if (hc_n2k_init() != ESP_OK) {
        ESP_LOGE(TAG, "TWAI init failed — PGN output disabled");
    }
    if (hc_nmea0183_init(g_cfg.nmea0183_baud) != ESP_OK) {
        ESP_LOGE(TAG, "NMEA0183 init failed");
    }

    /* ---------------- network (radio off unless something asks for it) ----------------
     * Wi-Fi is the one feature that can push this board over the 500 mA power budget,
     * and a soft-AP is an unauthenticated command interface on the air, so the role is
     * explicit: CONFIG_HC_WIFI_BOOT_MODE_* until a 'WIFI MODE=...' command overrides
     * it (persisted). Compiling the driver in is what makes that switch possible
     * without reflashing; nothing in the navigation path depends on any of it. */
#if CONFIG_HC_ENABLE_WIFI
    if (hc_cfg_wifi_role() != HC_WIFI_OFF) {
        /* Measured on this dev board from a USB supply: RF bring-up (phy_init)
         * trips the brown-out detector and the board reset-loops, with two GNSS
         * modules and PSRAM already loaded - and a soft-AP that dies a few
         * milliseconds after its first beacon looks from the laptop like a hotspot
         * that does not exist. A board that brown-out-loops while writing NVS is
         * worse than a board with no radio, so count consecutive brown-outs and
         * stop after three. Consecutive brown-outs, not plain boots: a reboot on a
         * bench nobody has joined yet is a working radio, not a failure. */
        g_cfg.radio_boot_tries = (esp_reset_reason() == ESP_RST_BROWNOUT)
                               ? (uint8_t)(g_cfg.radio_boot_tries + 1u) : 0u;
        hc_cfg_save();
        if (g_cfg.radio_boot_tries >= 3u) {
            ESP_LOGE(TAG, "%u boots in a row ended in a brown-out with the radio armed - the "
                          "supply cannot cover RF bring-up, so the radio stays down THIS boot. "
                          "Give the board >= 1 A at 5 V (USB3 port, short cable, and make sure a "
                          "second supply really reaches the board's 5 V rather than only the "
                          "GNSS modules). Stored role is KEPT as %s: 'WIFI ON' arms it right "
                          "now, and the next boot tries once again.",
                     (unsigned)g_cfg.radio_boot_tries, wmode_name((int)g_cfg.wifi_mode));
            /* Do NOT throw the role away. An earlier revision stored OFF here, which
             * turned a transient power problem into "the device forgot its network":
             * station is the standing configuration, and the streak counter - not the
             * role - is what protects the supply. Leaving the counter at 1 keeps a
             * retry on the next boot instead of latching the radio off forever. */
            g_cfg.radio_boot_tries = 1u;
            hc_cfg_save();
        } else {
            ESP_LOGI(TAG, "arming the radio (role=%s, brown-out streak %u/3)",
                     wmode_name((int)g_cfg.wifi_mode), (unsigned)g_cfg.radio_boot_tries);
            hc_wifi_start();
            if (g_cfg.web_enabled) {
                hc_web_start();
            }
        }
    } else if (g_cfg.wifi_silenced) {
        /* 'WIFI OFF' without SAVE: the network configuration is intact, only this
         * boot is quiet. Say so, because the alternative reading is "the device
         * forgot its Wi-Fi". */
        ESP_LOGW(TAG, "radio silenced for THIS boot ('WIFI OFF'); configured role is %s and is "
                      "still in NVS - a reboot brings it back, 'WIFI ON' does it right now",
                 wmode_name((int)g_cfg.wifi_mode));
    } else {
        ESP_LOGI(TAG, "Wi-Fi role OFF - 'WIFI MODE=AP' (own network, Web on 192.168.4.1) or "
                      "'WIFI MODE=STA SSID=... PASS=...' to udp/%u brings it up without a reboot",
                 (unsigned)g_cfg.cmd_port);
    }
#else
    ESP_LOGI(TAG, "Wi-Fi disabled (CONFIG_HC_ENABLE_WIFI=n): the 500 mA bench budget and the "
                  "RF environment both prefer it that way. UDP commands/telemetry still run if "
                  "some other IP path exists.");
#endif
    hc_udp_start();

    xTaskCreatePinnedToCore(task_sensors, "imu100", 4096, NULL, 20, &s_task_imu, HC_CORE_SOLVER);
    xTaskCreatePinnedToCore(task_solver,  "solve",  8192, NULL, 19, &s_task_solve, HC_CORE_SOLVER);
    xTaskCreatePinnedToCore(task_navout,  "navout", 4096, NULL, 12, &s_task_nav, HC_CORE_COMMS);
#if CONFIG_HC_CMD_ENABLE_CONSOLE
    /* lowest priority: it only ever runs when the wire has something typed on it */
    xTaskCreatePinnedToCore(task_cmd_console, "cmdcon", 4096, NULL, 4, NULL, HC_CORE_COMMS);
#endif

    /* Everything that has to survive a boot survived it: a PENDING OTA image
     * is now trusted (rollback cancelled). If this line never runs on a bad
     * image, the bootloader falls back to the previous slot by itself. */
    hc_ota_boot_ok();

    /* console report on the main task (core 0), then park it */
    for (int i = 0; i < 3600; i++) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        print_status();
        if (!hc_pps_both_locked() && i < 5) {
            ESP_LOGW(TAG, "1PPS not locked yet — check the 1PPS jumpers "
                          "(R13/R15 for TAU1201, R12/R14 for LC29H)");
        }
    }
    ESP_LOGW(TAG, "console report loop finished — buses keep running");
}
