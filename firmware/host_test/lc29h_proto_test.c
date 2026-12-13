/**
 * lc29h_proto_test.c — host unit tests for Quectel LC29H(EA) NMEA/PQTM/PAIR parser.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lc29h_proto.h"

static int fails;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        fails++; \
    } \
} while (0)

#define CHECK_NEAR(a, b, tol) CHECK(isfinite(a) && fabsf((float)(a) - (float)(b)) <= (tol))

int main(void)
{
    /* 1. Build + verify round-trip */
    {
        char buf[128];
        const size_t n = lc29h_build_nmea("PQTMCFGMSGRATE,W,PQTMTAR,1,1", buf, sizeof buf);
        CHECK(n > 10u);
        CHECK(strncmp(buf, "$PQTMCFGMSGRATE,W,PQTMTAR,1,1*09\r\n", n) == 0);
        CHECK(lc29h_nmea_verify(buf));
        /* Corrupt one character -> checksum must fail */
        buf[5] = 'X';
        CHECK(!lc29h_nmea_verify(buf));
    }

    /* 2. $PQTMTAR — RTK Fixed (quality=4) */
    {
        char frame[160];
        const size_t n = lc29h_build_nmea(
            "PQTMTAR,1,165034.000,4,,0.730,1.125,-2.350,211.450,0.250,0.125,0.080,21",
            frame, sizeof frame);
        CHECK(n > 0);
        lc29h_tar_t t;
        CHECK(lc29h_parse_pqtmtar(frame, &t));
        CHECK(t.valid);
        CHECK(t.msg_ver == 1u);
        CHECK(t.utc_ms == (16u * 3600u + 50u * 60u + 34u) * 1000u);
        CHECK(t.quality == LC29H_TAR_QUAL_FIXED);
        CHECK_NEAR(t.baseline_m, 0.730f, 1e-3f);
        CHECK_NEAR(t.pitch_deg, 1.125f, 1e-3f);
        CHECK_NEAR(t.roll_deg, -2.350f, 1e-3f);
        CHECK_NEAR(t.heading_deg, 211.450f, 1e-3f);
        CHECK_NEAR(t.acc_pitch_deg, 0.250f, 1e-3f);
        CHECK_NEAR(t.acc_roll_deg, 0.125f, 1e-3f);
        CHECK_NEAR(t.acc_heading_deg, 0.080f, 1e-3f);
        CHECK(t.used_sv == 21u);
    }

    /* 3. $PQTMTAR — RTK Float (quality=5) and invalid (quality=0, empty fields) */
    {
        char frame[160];
        lc29h_build_nmea("PQTMTAR,1,000102.500,5,,0.720,0.50,,359.80,1.20,,2.50,14",
                         frame, sizeof frame);
        lc29h_tar_t t;
        CHECK(lc29h_parse_pqtmtar(frame, &t));
        CHECK(t.valid);
        CHECK(t.quality == LC29H_TAR_QUAL_FLOAT);
        CHECK(t.utc_ms == 62500u);
        CHECK_NEAR(t.heading_deg, 359.80f, 1e-2f);
        CHECK(!isfinite(t.roll_deg));
        CHECK(t.used_sv == 14u);

        lc29h_build_nmea("PQTMTAR,1,000103.000,0,,,,,,,,,,0", frame, sizeof frame);
        CHECK(lc29h_parse_pqtmtar(frame, &t));
        CHECK(!t.valid);
        CHECK(t.quality == 0u);
        CHECK(!isfinite(t.heading_deg));
    }

    /* 4. $GNHDT / $GPHDT */
    {
        char frame[64];
        lc29h_build_nmea("GNHDT,123.45,T", frame, sizeof frame);
        lc29h_hdt_t h;
        CHECK(lc29h_parse_hdt(frame, &h));
        CHECK(h.valid);
        CHECK_NEAR(h.heading_deg, 123.45f, 1e-3f);

        lc29h_build_nmea("GNHDT,,T", frame, sizeof frame);
        CHECK(lc29h_parse_hdt(frame, &h));
        CHECK(!h.valid);
    }

    /* 5. $GNGGA */
    {
        char frame[160];
        lc29h_build_nmea(
            "GNGGA,052405.000,2242.58272,N,11423.34660,E,4,22,0.72,121.5,M,-1.2,M,0.5,0000",
            frame, sizeof frame);
        lc29h_gga_t g;
        CHECK(lc29h_parse_gga(frame, &g));
        CHECK(g.valid);
        CHECK(g.fix_quality == 4u);
        CHECK(g.n_sats == 22u);
        CHECK_NEAR(g.pos.lat_deg, 22.0 + 42.58272 / 60.0, 1e-5f);
        CHECK_NEAR(g.pos.lon_deg, 114.0 + 23.34660 / 60.0, 1e-5f);
        CHECK_NEAR(g.pos.hmsl_m, 121.5f, 1e-2f);
        CHECK_NEAR(g.pos.alt_m, 120.3f, 1e-2f);
        CHECK_NEAR(g.hdop, 0.72f, 1e-3f);
    }

    /* 6. $GNRMC */
    {
        char frame[160];
        lc29h_build_nmea(
            "GNRMC,052405.000,A,2242.58272,N,11423.34660,E,0.12,210.5,091226,,,R,V",
            frame, sizeof frame);
        lc29h_rmc_t r;
        CHECK(lc29h_parse_rmc(frame, &r));
        CHECK(r.valid);
        CHECK_NEAR(r.sog_kn, 0.12f, 1e-3f);
        CHECK_NEAR(r.cog_deg, 210.5f, 1e-2f);
    }

    /* 7. $xxGSV (GPS + BDS + Galileo with NMEA 4.11 trailing signal ID) */
    {
        char frame[160];
        lc29h_build_nmea("GBGSV,2,1,06,07,45,120,42,14,32,250,38,1", frame, sizeof frame);
        lc29h_gsv_t gsv;
        CHECK(lc29h_parse_gsv(frame, &gsv));
        CHECK(gsv.total_msgs == 2u && gsv.msg_num == 1u && gsv.n_sats == 2u);
        CHECK(gsv.sat[0].key == 207u && gsv.sat[0].elev == 45 && gsv.sat[0].azim == 120 && gsv.sat[0].cno == 42u);
        CHECK(gsv.sat[1].key == 214u && gsv.sat[1].cno == 38u);

        lc29h_build_nmea("GAGSV,1,1,01,13,60,045,44,7", frame, sizeof frame);
        CHECK(lc29h_parse_gsv(frame, &gsv));
        CHECK(gsv.n_sats == 1u && gsv.sat[0].key == 313u && gsv.sat[0].cno == 44u);
    }

    /* 8. $PQTMVERNO + init command list */
    {
        char frame[128], ver[64];
        lc29h_build_nmea("PQTMVERNO,LC29HEANR11A03S_RSA,2024/06/01,10:20:30", frame, sizeof frame);
        CHECK(lc29h_parse_verno(frame, ver, sizeof ver));
        CHECK(strcmp(ver, "LC29HEANR11A03S_RSA") == 0);

        size_t ncmd = 0;
        const char *const *cmds = lc29h_init_cmd_bodies(&ncmd);
        CHECK(cmds != NULL && ncmd >= 4u);
        for (size_t i = 0; i < ncmd; i++) {
            CHECK(lc29h_build_nmea(cmds[i], frame, sizeof frame) > 0u);
            CHECK(lc29h_nmea_verify(frame));
        }
    }

    printf("lc29h_proto_test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
