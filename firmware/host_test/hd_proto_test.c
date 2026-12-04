#include <math.h>
#include <stdio.h>
#include <string.h>
#include "hc_types.h"
#include "hd_proto.h"

int64_t esp_timer_get_time(void) { return 12345; }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* The identity used everywhere in the firmware: BDS is 200+PRN in 0x01 0x30 and
 * raw PRN in 0x02 0x57, so both sides must be normalised before they are compared. */
#define HD_KEY(sv, sig) hd_sv_key((uint16_t)(sv), (uint16_t)(sig))

int main(void)
{
    printf("hd_selftest  = %d (expect 0)\n", hd_selftest());
    CHECK(hd_selftest() == 0);

    /* angle maths (same checks as hc_angles_selftest) */
    CHECK(fabs(hc_wrap360f(-1.0f) - 359.0f) < 1e-4f);
    CHECK(fabs(hc_wrap360f(720.5f) - 0.5f) < 1e-3f);
    CHECK(fabs(hc_ang_diff_deg(0.5f, 359.5f) - 1.0f) < 1e-4f);
    CHECK(fabs(hc_ang_diff_deg(359.5f, 0.5f) + 1.0f) < 1e-4f);
    CHECK(fabs(hc_wrap_half(0.6f) + 0.4f) < 1e-5f);
    CHECK(fabs(hc_wrap_half(-0.6f) - 0.4f) < 1e-5f);
    CHECK(fabs(hc_wrap_pi((float)(2*HC_PI)) ) < 1e-6f);

    /* signal helpers */
    CHECK(hd_sig_is_l5(0x0402));
    CHECK(!hd_sig_is_l5(0x0002));
    CHECK(hd_sig_is_bds(0x0420));
    CHECK(!hd_sig_is_bds(0x0402));
    CHECK(hd_sv_key(25, 0x0420) == 225);
    CHECK(hd_sv_key(7, 0x0002) == 7);
    CHECK(fabs(hd_sig_wavelength(0x0420) - HC_LAMBDA_L5) < 1e-6f);

    /* ---- P0-1: carrier wavelengths, straight from c/f ------------------
     * HC_LAMBDA_L5 used to be 0.1176747 m, i.e. the frequency 1176.45 MHz with
     * the decimal point moved: 2.165x short.  The mod-1 model turns a 0.73 m
     * baseline into phase cycles, so every L5/E5a/B2a channel was predicting a
     * phase 34% larger than reality and fighting the L1 channels for the same
     * heading.  BDS B1I (1561.098 MHz) used to be called L1: 0.91% of a
     * wavelength, which is 0.035 cycle on this baseline - twice the noise floor
     * this design targets. */
    CHECK(fabsf(HC_LAMBDA_L1  - (float)(299792458.0  / 1575.42e6))  < 1e-6f);
    CHECK(fabsf(HC_LAMBDA_B1I - (float)(299792458.0  / 1561.098e6)) < 1e-6f);
    CHECK(fabsf(HC_LAMBDA_L5  - (float)(299792458.0  / 1176.45e6))  < 1e-6f);
    CHECK(fabs(hd_sig_wavelength(0x0002) - 0.1902937) < 1e-6);   /* GPS L1CA */
    CHECK(fabs(hd_sig_wavelength(0x0010) - 0.1902937) < 1e-6);   /* GAL E1   */
    CHECK(fabs(hd_sig_wavelength(0x0020) - 0.1920395) < 1e-6);   /* BDS B1I  */
    CHECK(fabs(hd_sig_wavelength(0x0021) - 0.1920395) < 1e-6);   /* BDS B1I GEO */
    CHECK(fabs(hd_sig_wavelength(0x0402) - 0.2548280) < 1e-6);   /* GPS L5   */
    CHECK(fabs(hd_sig_wavelength(0x0410) - 0.2548280) < 1e-6);   /* GAL E5a  */
    CHECK(fabs(hd_sig_wavelength(0x0420) - 0.2548280) < 1e-6);   /* BDS B2a  */
    CHECK(hd_sig_is_b1i(0x0020) && hd_sig_is_b1i(0x0021));
    CHECK(!hd_sig_is_b1i(0x0420));        /* B2a is the L5 band, not B1I */
    CHECK(!hd_sig_is_b1i(0x0002));

    /* ---- P0-2: double-difference groups --------------------------------
     * Only channels measured on the same RF chain at the same frequency may share
     * a double difference; the B1I GEO signal joins the B1I group, everything else
     * keeps its own. */
    CHECK(hd_sig_group(0x0021) == hd_sig_group(0x0020));
    CHECK(hd_sig_group(0x0002) != hd_sig_group(0x0402));
    CHECK(hd_sig_group(0x0002) != hd_sig_group(0x0020));
    CHECK(hd_sig_group(0x0010) != hd_sig_group(0x0002));   /* E1 is not L1CA */
    CHECK(hd_sig_group(0x0420) != hd_sig_group(0x0020));
    CHECK(hd_sig_group(0x0410) != hd_sig_group(0x0402));

    /* ---- end-to-end: build a synthetic 0x01 0x30 and parse it back ---- */
    static uint8_t pay[8 + 24];
    uint32_t itow = 123456u, nch = 1u;
    memcpy(&pay[0], &itow, 4);
    memcpy(&pay[4], &nch, 4);
    uint16_t svid = 205; uint8_t hb = 0, ub = 1, cno = 44; int8_t el = 65;
    int16_t az = 130; int32_t prr = -250; float dop = -2.5f; double pr = 2.1e7;
    uint8_t *r = &pay[8];
    memcpy(r + 0, &svid, 2); r[2] = hb; r[3] = ub; r[4] = cno; r[5] = (uint8_t)el;
    memcpy(r + 6, &az, 2); memcpy(r + 8, &prr, 4);
    memcpy(r + 12, &dop, 4); memcpy(r + 16, &pr, 8);

    uint8_t frame[64];
    size_t n = hd_build(frame, sizeof frame, HD_CLS_NAV, HD_ID_NAV_SVINFO, pay, sizeof pay);
    CHECK(n == 6 + sizeof pay + 2);

    static uint8_t store[HD_MAX_PAYLOAD];
    hd_rx_t rx; hd_rx_init(&rx, store, sizeof store);
    hd_msg_t msg; bool got = false;
    for (size_t i = 0; i < n; i++) {
        if (hd_rx_byte(&rx, frame[i], &msg)) { got = true; break; }
    }
    CHECK(got);
    CHECK(msg.cls == HD_CLS_NAV && msg.id == HD_ID_NAV_SVINFO);
    CHECK(msg.len == sizeof pay);

    hd_svinfo_rec_t recs[4]; int nr = 0; uint32_t got_itow = 0;
    CHECK(hd_parse_svinfo(&msg, &got_itow, recs, 4, &nr));
    CHECK(nr == 1 && got_itow == 123456u);
    CHECK(recs[0].svid == 205 && recs[0].cno == 44 && recs[0].elev == 65 && recs[0].azim == 130);
    CHECK(fabs(recs[0].doppler + 2.5f) < 1e-6f);
    CHECK(fabs(recs[0].pseudorange - 2.1e7) < 1e-3);
    printf("svinfo roundtrip: itow=%u elev=%d az=%d pr=%.1f dop=%.3f\n",
           got_itow, recs[0].elev, recs[0].azim, recs[0].pseudorange, recs[0].doppler);

    /* ---- corrupt checksum must be rejected, then resynchronise ---- */
    frame[n - 1] ^= 0xFF;
    hd_rx_init(&rx, store, sizeof store);
    got = false;
    for (size_t i = 0; i < n; i++) {
        if (hd_rx_byte(&rx, frame[i], &msg)) got = true;
    }
    CHECK(!got);
    CHECK(rx.n_ckerr == 1);
    /* resync: garbage then a valid MON-VER frame */
    const uint8_t junk[] = { 0x00, 0xF1, 0x22, '$', 'x' };
    uint8_t good[16];
    n = hd_build(good, sizeof good, HD_CLS_MON, HD_ID_MON_VER, NULL, 0);
    hd_rx_init(&rx, store, sizeof store);
    got = false;
    for (size_t i = 0; i < sizeof junk; i++) hd_rx_byte(&rx, junk[i], &msg);
    for (size_t i = 0; i < n; i++) if (hd_rx_byte(&rx, good[i], &msg)) got = true;
    CHECK(got && msg.cls == 0x0A && msg.id == 0x04 && msg.len == 0);

    /* ---- 0x02 0x57 raw block round trip ---- */
    static uint8_t rp[HD_RAWX_HDR_BYTES + 2 * HD_RAWX_REC_BYTES];
    memset(rp, 0, sizeof rp);
    double te = 302400.0, tr = 302400.000123;
    memcpy(&rp[0], &te, 8); memcpy(&rp[16], &tr, 8);
    uint8_t *c0 = &rp[HD_RAWX_HDR_BYTES];
    uint16_t sv = 29, sig = 0x0402; int16_t h4 = 0, br = 0;
    float cf = 0.25f, caf = 0.8125f; double nc = 2150000.5, nk = 1023000.0;
    memcpy(c0 + 0, &sv, 2); memcpy(c0 + 2, &sig, 2);
    memcpy(c0 + 4, &h4, 2); memcpy(c0 + 6, &br, 2);
    memcpy(c0 + 8, &cf, 4); memcpy(c0 + 12, &caf, 4);
    memcpy(c0 + 16, &nc, 8); memcpy(c0 + 24, &nk, 8);
    c0[45] = 7; uint16_t h46 = 0x013C; memcpy(c0 + 46, &h46, 2);   /* snr = 0x3C = 60 */
    hd_rawx_rec_t rr[4]; int nrr = 0; double t1 = 0, t2 = 0;
    hd_msg_t m2 = { .cls = HD_CLS_RXM, .id = HD_ID_RXM_RAWX, .len = sizeof rp, .pay = rp };
    CHECK(hd_parse_rawx(&m2, &t1, &t2, rr, 4, &nrr));
    CHECK(nrr == 2);           /* second (zero) record is still parsed */
    CHECK(rr[1].sv == 0);
    CHECK(fabs(t1 - 302400.0) < 1e-9);
    CHECK(rr[0].sv == 29 && rr[0].sig == 0x0402 && rr[0].snr == 60 && rr[0].lock == 7);
    CHECK(fabs(rr[0].carr_frac - 0.8125f) < 1e-9f);
    CHECK(fabs(rr[0].nco_carr - 2150000.5) < 1e-9);

    /* ---- layout fitter: the shipped HD8040D firmware does NOT use 260 + N*48.
     * Outdoor frames measured 2034 B (ANT1) and 2042 B (ANT2); a difference of
     * 8 B is smaller than one record, so the header itself grows. Feed a frame
     * with a different header/stride and require the fitter to recover it. */
    static uint8_t ap[2034];
    memset(ap, 0, sizeof ap);
    memcpy(&ap[0], &te, 8);
    const uint16_t ahdr = 274, astr = 40;
    for (int i = 0; i < (int)((sizeof ap - ahdr) / astr); i++) {
        uint8_t *r = &ap[ahdr + (size_t)i * astr];
        uint16_t s = (uint16_t)(20 + i);
        uint16_t sg = 0x0002;
        float c = 0.02f * (float)i, p = 0.01f * (float)i;   /* both inside [0,1) */
        memcpy(r + 0, &s, 2); memcpy(r + 2, &sg, 2);
        memcpy(r + 8, &c, 4); memcpy(r + 12, &p, 4);
    }
    hd_msg_t m3 = { .cls = HD_CLS_RXM, .id = HD_ID_RXM_RAWX, .len = sizeof ap, .pay = ap };
    hd_rawx_layout_t lay;
    CHECK(hd_rawx_fit(&m3, &lay));
    CHECK(lay.hdr == ahdr && lay.stride == astr);
    CHECK(lay.n == (int)((sizeof ap - ahdr) / astr) && lay.good == lay.n && !lay.spec);
    hd_rawx_rec_t ar[64];
    int na = 0;
    CHECK(hd_parse_rawx(&m3, &t1, &t2, ar, 64, &na));
    CHECK(na == (int)((sizeof ap - ahdr) / astr));
    CHECK(ar[0].sv == 20 && ar[5].sv == 25);
    /* an empty (all-zero) frame must not be invented into a fake layout */
    static uint8_t zp[900];
    memset(zp, 0, sizeof zp);
    memcpy(&zp[0], &te, 8);
    hd_msg_t m4 = { .cls = HD_CLS_RXM, .id = HD_ID_RXM_RAWX, .len = sizeof zp, .pay = zp };
    CHECK(!hd_rawx_fit(&m4, &lay) || lay.good == 0);

    /* ---------- position: real NAV-POSLLH bytes off the bench wire ----------
     * ANT0, 28 B, captured from the shipped HD8040D firmware. Decoding these to the
     * bench's neighbourhood (lat 22.71, lon 114.39, about 130 m above sea level) is what
     * established that the message uses the u-blox V3 layout - the protocol itself
     * is undocumented, and the module refuses to switch NMEA output on, so this is
     * the only way the compass can report latitude and longitude at all. */
    static const uint8_t posllh[] = {
        0xF8, 0xA1, 0xEE, 0x17, 0x08, 0x68, 0x2E, 0x44, 0x22, 0x36, 0x89, 0x0D,
        0xC9, 0x03, 0x02, 0x00, 0x7D, 0x08, 0x02, 0x00, 0xBD, 0x19, 0x00, 0x00,
        0x36, 0x13, 0x00, 0x00,
    };
    hd_pos_t pos;
    CHECK(hd_parse_posllh(posllh, sizeof posllh, &pos));
    CHECK(fabs(pos.lon_deg - 114.3891976) < 1e-6);
    CHECK(fabs(pos.lat_deg - 22.7096098) < 1e-6);
    CHECK(fabs(pos.alt_m - 132.041f) < 0.01f);
    CHECK(fabs(pos.hmsl_m - 133.245f) < 0.01f);
    CHECK(fabs(pos.hacc_m - 6.589f) < 0.01f);
    CHECK(pos.itow_ms == 401515000u);

    static uint8_t zero[28];
    memset(zero, 0, sizeof zero);
    CHECK(!hd_parse_posllh(zero, sizeof zero, &pos));    /* no fix, not (0,0) */

    uint8_t flipped[28];
    memcpy(flipped, posllh, sizeof flipped);
    flipped[11] = 0x7F;                                  /* latitude -> 210 deg */
    CHECK(!hd_parse_posllh(flipped, sizeof flipped, &pos));
    CHECK(!hd_parse_posllh(posllh, 20, &pos));           /* truncated */

    /* The GGA sentence the 0183 port ships. Time is GPS-18 s (leap seconds since
     * 2017): this receiver's own time messages are not enabled, so the offset is a
     * constant - see HD_GPS_LEAP_MS. HDOP is left empty rather than invented. */
    char gga[128];
    const size_t glen = hd_build_gga(&pos, 13, -1.0f, gga, sizeof gga);
    CHECK(glen > 0);
    CHECK(strstr(gga, "GNGGA,153137.000,") != NULL);
    CHECK(strstr(gga, "2242.5765880,N,") != NULL);
    CHECK(strstr(gga, "11423.3518560,E,") != NULL);
    CHECK(strstr(gga, "1,13,,") != NULL);                /* SPS fix, 13 SVs, no HDOP */
    CHECK(strstr(gga, "M,-1.20,M,,") != NULL);              /* geoid offset from hEll-hMSL */
    CHECK(hd_build_gga(NULL, 13, -1.0f, gga, sizeof gga) == 0);

    /* ============ P1-2: pairing one satellite's channel between receivers ============ */
    {
        const hd_chan_id_t a[4] = {
            { HD_KEY(5, 0x0000),   5, 0x0000, 45 },   /* GPS 5 L1CA           */
            { HD_KEY(5, 0x0400),   5, 0x0400, 44 },   /* GPS 5 L5             */
            { HD_KEY(201, 0x0020), 201, 0x0020, 40 }, /* BDS GEO, 200+PRN     */
            { HD_KEY(11, 0x0020),  11, 0x0020, 38 },
        };
        const hd_chan_id_t b[4] = {
            { HD_KEY(5, 0x0400),   5, 0x0400, 43 },
            { HD_KEY(201, 0x0021), 201, 0x0021, 41 }, /* B1I GEO sub-signal   */
            { HD_KEY(11, 0x0020),  11, 0x0020, 39 },
            { HD_KEY(11, 0x0020),  11, 0x0020, 50 },  /* duplicate, stronger  */
        };
        int map[4];
        hd_chan_match_t st;
        const int n = hd_chan_pair(a, 4, b, 4, map, &st);
        CHECK(n == 3);
        CHECK(map[0] == -1);                 /* L1CA has no L1CA peer here */
        CHECK(map[1] == 0);                  /* L5 paired with L5, not L1CA */
        CHECK(map[2] == 1);                  /* B1I MEO <-> B1I GEO: same chain */
        CHECK(map[3] == 3);                  /* duplicate -> stronger copy */
        CHECK(st.only_a == 1 && st.only_b == 1);   /* only_b is the weaker duplicate:
                                                    * a second copy of a satellite is
                                                    * real but unusable, so it is
                                                    * counted, not silently matched */
        CHECK(st.dup_b == 1 && st.dup_a == 0);
        CHECK(st.sv_min_a == 5 && st.sv_max_a == 5);
    }
    {
        /* The failure mode the review warns about: when the two receivers number the
         * same satellite differently the channels simply do not match, and the sv
         * ranges of what did NOT match are the only thing that says so. Without them
         * satellites vanish silently and the double-difference set shrinks for no
         * stated reason - which is how a mapping bug hides for months. */
        const hd_chan_id_t a[2] = { { 1, 1, 0x0021, 40 }, { 7, 7, 0x0021, 39 } };
        const hd_chan_id_t b[2] = { { 201, 201, 0x0020, 40 }, { 207, 207, 0x0020, 41 } };
        int map[2];
        hd_chan_match_t st;
        CHECK(hd_chan_pair(a, 2, b, 2, map, &st) == 0);
        CHECK(st.only_a == 2 && st.only_b == 2);
        CHECK(st.sv_min_a == 1 && st.sv_max_a == 7);
        CHECK(st.sv_min_b == 201 && st.sv_max_b == 207);
    }

    printf("\n%d failure(s)\n", fails);    return fails ? 1 : 0;
}
