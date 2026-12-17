/**
 * hc_tlm_test.c — the UDP sentence wire format, pinned by tests (PROTOCOL.md §3).
 *
 * What matters here is not the wording but the invariants a logger depends on:
 *  - every sentence is '$' + body + '*' + 2 hex checksum + CRLF;
 *  - a suppressed heading is the literal "nan", never a plausible 0.0;
 *  - a sentence that does not fit is dropped whole, so a truncated datagram can
 *    never reach the parser with a half-written field.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_tlm.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/** Split the buffer into sentences and verify each one independently. */
static int check_sentences(const char *buf, int len, int *out_n)
{
    int n = 0, i = 0;
    while (i < len) {
        if (buf[i] != '$') {
            printf("  byte %d is %02X, expected '$'\n", i, (unsigned char)buf[i]);
            return -1;
        }
        const char *star = memchr(buf + i, '*', (size_t)(len - i));
        if (!star) {
            printf("  sentence %d has no checksum delimiter\n", n);
            return -1;
        }
        if (star[-1] == ',') {
            printf("  sentence %d ends with a dangling comma (truncated field)\n", n);
            return -1;
        }
        const unsigned hi = (unsigned)star[1], lo = (unsigned)star[2];
        const int want = (int)(((hi >= 'a') ? hi - 'a' + 10 : (hi >= 'A' ? hi - 'A' + 10 : hi - '0')) * 16 +
                               ((lo >= 'a') ? lo - 'a' + 10 : (lo >= 'A' ? lo - 'A' + 10 : lo - '0')));
        CHECK(hc_tlm_checksum(buf + i) == (uint8_t)want);
        /* CRLF straight after the checksum */
        CHECK(star[3] == '\r' && star[4] == '\n');
        n++;
        i = (int)(star - buf) + 5;
    }
    if (out_n) {
        *out_n = n;
    }
    return 0;
}

int main(void)
{
    static char buf[1200];

    /* ---- checksum, against the XOR an NMEA tool computes over the same body ---- */
    uint8_t exp = 0;
    for (const char *p = "HCLP1,1,2,3"; *p; p++) {
        exp ^= (uint8_t)*p;
    }
    CHECK(hc_tlm_checksum("$HCLP1,1,2,3") == exp);
    CHECK(hc_tlm_checksum("HCLP1,1,2,3") == exp);      /* leading '$' is ignored */
    CHECK(hc_tlm_checksum("HCLP1,1,2,3*7F") == exp);   /* trailing '*' stops it  */

    /* ---- navigation sentence: a suppressed heading must say "nan" ---- */
    hc_tlm_nav_t n;
    memset(&n, 0, sizeof n);
    n.seq = 17;
    n.t_us = 12345678;
    n.hdg_true_deg = NAN;                       /* output suppressed by the gates */
    n.hdg_mag_deg = 283.76f;
    n.roll_deg = -1.20f;
    n.pitch_deg = 2.30f;
    n.rot_degs = 1.003f;
    n.src = 0;
    n.valid = false;
    n.fix = false;
    n.rms_cycles = NAN;
    n.dd_sigma_cycles = 0.2080f;
    n.worst_res_cycles = 0.1480f;
    n.nsat = 12;
    n.ndd = 11;
    n.nchan = 42;
    n.n_inlier = 10;
    n.n_outlier = 1;
    n.n_ch_in = 42;
    n.n_ch_snr = 30;
    n.n_ch_pair = 20;
    n.n_ch_geo = 13;
    n.n_ch_elev = 13;
    n.mag_hdg_deg = 283.76f;
    n.b_norm_uT = 163.2f;
    n.mag_temp_c = 31.4f;
    n.gyro[0] = 0.0012f;
    n.acc[0] = 0.02f;
    n.mag[0] = 5.0f;

    const int len = hc_tlm_build_nav(&n, buf, sizeof buf);
    CHECK(len > 0 && len < (int)sizeof buf);
    CHECK(strncmp(buf, "$HCLP1,", 7) == 0);
    CHECK(strstr(buf, "$HCLPI,") != NULL);       /* the IMU line follows the nav line */
    CHECK(strstr(buf, "nan") != NULL);           /* suppressed heading is explicit */
    CHECK(strstr(buf, ",nan,") != NULL);
    CHECK(check_sentences(buf, len, NULL) == 0);
    /* Field order is frozen: seq,t_us,valid,fix,magvalid,decset,src,hdg_true,...
     * so the 8th field must be the literal nan when the heading is suppressed. */
    {
        char line[256];
        const char *nl = memchr(buf, '\n', (size_t)len);
        const int ll = (int)((nl ? nl - buf : len) - 1);   /* drop the CR */
        CHECK(ll > 0 && ll < (int)sizeof line);
        memcpy(line, buf, (size_t)ll);
        line[ll] = '\0';
        int field = 0;
        const char *p = strchr(line, ',');
        while (p && field < 7) {
            p = strchr(p + 1, ',');
            field++;
        }
        CHECK(p && strncmp(p + 1, "nan", 3) == 0);
    }
    printf("nav sentence:\n  %.*s", len, buf);

    /* ---- debug counters ---- */
    hc_tlm_dbg_t d;
    memset(&d, 0, sizeof d);
    d.rx_bytes[0] = 100000;
    d.rx_bytes[1] = 99000;
    d.raw_epochs[0] = 4242;
    d.raw_epochs[1] = 4240;
    d.ckerr[0] = 3;
    d.ckerr[1] = 2;
    d.drop[0] = 0;
    d.drop[1] = 0;
    d.n2k_tx = 1000;
    d.n2k_err = 0;
    d.nmea0183_tx = 500;
    d.imu_err = 0;
    d.mag_err = 0;
    d.pps_edges[0] = 100;
    d.pps_edges[1] = 100;
    d.pps_jitter_ns[0] = 12;
    d.pps_jitter_ns[1] = 14;
    d.pps_skew_ns = 3;
    d.vin_V = NAN;                              /* VIN telemetry disabled on the bench */
    d.stack_free_words = 2416;
    d.wifi_rssi = -57;
    d.web_clients = 1;
    d.n_chan[0] = 36;
    d.n_chan[1] = 35;
    d.best_cno[0] = 48;
    d.best_cno[1] = 43;
    d.best_snr[0] = 51;
    d.best_snr[1] = 47;
    d.wifi_mode = 2;                            /* AP role, one station joined */
    d.ap_sta = 1;

    const int dl = hc_tlm_build_dbg(&d, buf, sizeof buf);
    CHECK(dl > 0);
    CHECK(strncmp(buf, "$HCLXB,", 7) == 0);
    CHECK(check_sentences(buf, dl, NULL) == 0);
    CHECK(strstr(buf, "nan") != NULL);           /* floating VIN says so */
    CHECK(strstr(buf, "36,48,51,35,43,47") != NULL);   /* RF health tail */
    CHECK(strstr(buf, ",2,1*") != NULL);        /* radio role + AP station count,
                                                  * appended last, never inserted */
    printf("debug sentence:\n  %.*s", dl, buf);

    /* ---- satellite rows: chunked, and every chunk is a complete sentence ---- */
    hc_tlm_sv_t sv[7];
    for (int i = 0; i < 7; i++) {
        memset(&sv[i], 0, sizeof sv[i]);
        sv[i].sv = (uint16_t)(1 + i * 10);
        sv[i].elev = (int8_t)(20 + i * 8);
        sv[i].azim = (int16_t)(-140 + i * 40);
        sv[i].cno = (uint8_t)(26 + i);
        sv[i].snr = (uint8_t)(34 + i);
        sv[i].lock = 11;
        sv[i].sig = 0x0402;
        sv[i].carr_frac = 0.84f + 0.01f * (float)i;
        sv[i].pseudrange_m_km = 20316.6f;
    }
    int nsent = 0;
    const int sl = hc_tlm_build_svs(sv, 7, 2, 99, buf, sizeof buf);
    CHECK(sl > 0);
    CHECK(check_sentences(buf, sl, &nsent) == 0);
    CHECK(nsent == 4);                          /* ceil(7/2) */
    CHECK(strstr(buf, ";") != NULL);            /* rows share one sentence */
    CHECK(strstr(buf, "nan") == NULL);          /* nothing here is undefined */
    printf("satellite sentences: %d sentences, %d bytes\n", nsent, sl);
    /* Dump the bytes verbatim: tlm_roundtrip_test.py feeds them to udp_tool.py,
     * the receiver the operator actually uses. Keep one sentence per line. */
    for (int i = 0, start = 0; i < sl; i++) {
        if (buf[i] == '\r' && i + 1 < sl && buf[i + 1] == '\n') {
            printf("%.*s\n", i - start, buf + start);
            start = i + 2;
        }
    }

    /* A tiny buffer must not produce a half-written row: either one complete
     * sentence or nothing at all. */
    char small[48];
    const int nsmall = hc_tlm_build_svs(sv, 7, 2, 99, small, sizeof small);
    if (nsmall > 0) {
        CHECK(check_sentences(small, nsmall, NULL) == 0);
    }
    char tinier[16];
    CHECK(hc_tlm_build_svs(sv, 7, 2, 99, tinier, sizeof tinier) == 0);

    /* cap=0 and NULL must not crash or write */
    CHECK(hc_tlm_build_nav(&n, buf, 0) == 0);
    CHECK(hc_tlm_build_dbg(&d, NULL, 100) == 0);
    CHECK(hc_tlm_build_svs(NULL, 3, 2, 1, buf, sizeof buf) == 0);

    {   /* $HCMAG: the calibration archive line (mag_record.py consumes it) */
        char b[96];
        const float m[3] = { -12.5f, 40.25f, -3.0f };
        const int n = hc_tlm_build_mag(9, 123456000LL, m, b, sizeof b);
        CHECK(n > 0 && strncmp(b, "$HCMAG,9,123456,", 14) == 0);
        CHECK(strstr(b, "-12.50,40.25,-3.00*") != NULL);
        const char *star = strstr(b, "*");
        CHECK(star && hc_tlm_checksum(b) == (uint8_t)strtol(star + 1, NULL, 16));
        char tiny[8];
        CHECK(hc_tlm_build_mag(1, 0, m, tiny, sizeof tiny) == 0);
    }

    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
