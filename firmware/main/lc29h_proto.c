/**
 * lc29h_proto.c — Quectel LC29H(EA) NMEA 0183 / PQTM / PAIR protocol codec.
 */
#include "lc29h_proto.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_types.h"

/* ----------------------------------------------------------- checksum/frame */
static int hex_val(char c)
{
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
    if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
    return -1;
}

bool lc29h_nmea_verify(const char *sentence)
{
    if (!sentence || !*sentence) {
        return false;
    }
    const char *p = (*sentence == '$') ? (sentence + 1) : sentence;
    const char *star = strchr(p, '*');
    if (!star || star == p || !star[1] || !star[2]) {
        return false;
    }
    const int hi = hex_val(star[1]);
    const int lo = hex_val(star[2]);
    if (hi < 0 || lo < 0) {
        return false;
    }
    uint8_t calc = 0;
    for (const char *q = p; q < star; q++) {
        calc ^= (uint8_t)*q;
    }
    return calc == (uint8_t)((hi << 4) | lo);
}

size_t lc29h_build_nmea(const char *body, char *out, size_t cap)
{
    if (!body || !*body || !out) {
        return 0;
    }
    const size_t blen = strlen(body);
    /* '$' + body + '*' + 2 hex + "\r\n" + NUL */
    if (blen + 7u > cap) {
        return 0;
    }
    uint8_t cs = 0;
    for (size_t i = 0; i < blen; i++) {
        cs ^= (uint8_t)body[i];
    }
    const int n = snprintf(out, cap, "$%s*%02X\r\n", body, (unsigned)cs);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

/* ------------------------------------------------------------ field helpers */
/* Extract comma-separated field `idx` (0-based from after '$') up to ',' or '*'.
 * Returns false if fewer than `idx` commas exist. Empty fields return true with
 * out[0] == '\0'. */
static bool nmea_field(const char *sentence, int idx, char *out, size_t cap)
{
    if (!sentence || !out || cap == 0 || idx < 0) {
        return false;
    }
    const char *p = (*sentence == '$') ? (sentence + 1) : sentence;
    int cur = 0;
    while (*p && *p != '*' && *p != '\r' && *p != '\n') {
        if (cur == idx) {
            size_t n = 0;
            while (*p && *p != ',' && *p != '*' && *p != '\r' && *p != '\n') {
                if (n + 1u < cap) {
                    out[n++] = *p;
                }
                p++;
            }
            out[n] = '\0';
            return true;
        }
        if (*p == ',') {
            cur++;
        }
        p++;
    }
    if (cur == idx) {
        out[0] = '\0';
        return true;
    }
    return false;
}

static bool parse_float_opt(const char *s, float *out)
{
    if (!s || !*s) {
        *out = NAN;
        return false;
    }
    char *end = NULL;
    const float v = strtof(s, &end);
    if (end == s || !isfinite(v)) {
        *out = NAN;
        return false;
    }
    *out = v;
    return true;
}

/* Convert NMEA hhmmss.sss to milliseconds past UTC midnight. */
static uint32_t parse_utc_ms(const char *s)
{
    if (!s || strlen(s) < 6u) {
        return 0;
    }
    if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) ||
        !isdigit((unsigned char)s[2]) || !isdigit((unsigned char)s[3]) ||
        !isdigit((unsigned char)s[4]) || !isdigit((unsigned char)s[5])) {
        return 0;
    }
    const uint32_t hh = (uint32_t)((s[0] - '0') * 10 + (s[1] - '0'));
    const uint32_t mm = (uint32_t)((s[2] - '0') * 10 + (s[3] - '0'));
    const double   ss = atof(s + 4);
    if (hh >= 24u || mm >= 60u || ss < 0.0 || ss >= 61.0) {
        return 0;
    }
    return (hh * 3600u + mm * 60u) * 1000u + (uint32_t)llround(ss * 1000.0);
}

static bool parse_coord_deg(const char *v, char hemi, double *out)
{
    if (!v || !*v || (hemi != 'N' && hemi != 'S' && hemi != 'E' && hemi != 'W')) {
        return false;
    }
    const char *dot = strchr(v, '.');
    if (!dot || (dot - v) < 4) {
        return false;
    }
    const int ndeg = (int)(dot - v) - 2;
    if (ndeg <= 0 || ndeg > 3) {
        return false;
    }
    char degbuf[4];
    memcpy(degbuf, v, (size_t)ndeg);
    degbuf[ndeg] = '\0';
    const double deg = atof(degbuf);
    const double min = atof(v + ndeg);
    double val = deg + min / 60.0;
    if (hemi == 'S' || hemi == 'W') {
        val = -val;
    }
    if (!isfinite(val)) {
        return false;
    }
    *out = val;
    return true;
}

/* --------------------------------------------------------------- $PQTMTAR */
bool lc29h_parse_pqtmtar(const char *sentence, lc29h_tar_t *out)
{
    if (!sentence || !out || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char f[32];
    if (!nmea_field(sentence, 0, f, sizeof f) || strcmp(f, "PQTMTAR") != 0) {
        return false;
    }

    lc29h_tar_t t;
    memset(&t, 0, sizeof t);
    t.baseline_m = t.pitch_deg = t.roll_deg = t.heading_deg = NAN;
    t.acc_pitch_deg = t.acc_roll_deg = t.acc_heading_deg = NAN;

    if (nmea_field(sentence, 1, f, sizeof f) && f[0]) {
        t.msg_ver = (uint8_t)atoi(f);
    }
    if (nmea_field(sentence, 2, f, sizeof f) && f[0]) {
        t.utc_ms = parse_utc_ms(f);
    }
    if (nmea_field(sentence, 3, f, sizeof f) && f[0]) {
        t.quality = (uint8_t)atoi(f);
    }
    /* field 4 = reserved */
    if (nmea_field(sentence, 5, f, sizeof f)) { parse_float_opt(f, &t.baseline_m); }
    if (nmea_field(sentence, 6, f, sizeof f)) { parse_float_opt(f, &t.pitch_deg); }
    if (nmea_field(sentence, 7, f, sizeof f)) { parse_float_opt(f, &t.roll_deg); }
    if (nmea_field(sentence, 8, f, sizeof f)) {
        if (parse_float_opt(f, &t.heading_deg)) {
            t.heading_deg = hc_wrap360f(t.heading_deg);
        }
    }
    if (nmea_field(sentence, 9,  f, sizeof f)) { parse_float_opt(f, &t.acc_pitch_deg); }
    if (nmea_field(sentence, 10, f, sizeof f)) { parse_float_opt(f, &t.acc_roll_deg); }
    if (nmea_field(sentence, 11, f, sizeof f)) { parse_float_opt(f, &t.acc_heading_deg); }
    if (nmea_field(sentence, 12, f, sizeof f) && f[0]) {
        const int sv = atoi(f);
        t.used_sv = (sv > 0 && sv <= 255) ? (uint8_t)sv : 0u;
    }

    t.valid = (t.quality > 0u) && isfinite(t.heading_deg);
    *out = t;
    return true;
}

/* ----------------------------------------------------------------- $xxHDT */
bool lc29h_parse_hdt(const char *sentence, lc29h_hdt_t *out)
{
    if (!sentence || !out || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char f[24];
    if (!nmea_field(sentence, 0, f, sizeof f) || strlen(f) != 5u ||
        strcmp(f + 2, "HDT") != 0) {
        return false;
    }
    lc29h_hdt_t h = { .heading_deg = NAN, .valid = false };
    char ind[8];
    if (nmea_field(sentence, 1, f, sizeof f) && parse_float_opt(f, &h.heading_deg) &&
        nmea_field(sentence, 2, ind, sizeof ind) && ind[0] == 'T') {
        h.heading_deg = hc_wrap360f(h.heading_deg);
        h.valid = true;
    }
    *out = h;
    return true;
}

/* ----------------------------------------------------------------- $xxGGA */
bool lc29h_parse_gga(const char *sentence, lc29h_gga_t *out)
{
    if (!sentence || !out || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char f[32];
    if (!nmea_field(sentence, 0, f, sizeof f) || strlen(f) != 5u ||
        strcmp(f + 2, "GGA") != 0) {
        return false;
    }
    lc29h_gga_t g;
    memset(&g, 0, sizeof g);
    g.hdop = NAN;

    if (nmea_field(sentence, 1, f, sizeof f) && f[0]) {
        g.pos.itow_ms = parse_utc_ms(f);
    }
    char hemi[4];
    bool lat_ok = false, lon_ok = false;
    if (nmea_field(sentence, 2, f, sizeof f) && nmea_field(sentence, 3, hemi, sizeof hemi)) {
        lat_ok = parse_coord_deg(f, hemi[0], &g.pos.lat_deg);
    }
    if (nmea_field(sentence, 4, f, sizeof f) && nmea_field(sentence, 5, hemi, sizeof hemi)) {
        lon_ok = parse_coord_deg(f, hemi[0], &g.pos.lon_deg);
    }
    if (nmea_field(sentence, 6, f, sizeof f) && f[0]) {
        g.fix_quality = (uint8_t)atoi(f);
    }
    if (nmea_field(sentence, 7, f, sizeof f) && f[0]) {
        g.n_sats = (uint8_t)atoi(f);
    }
    if (nmea_field(sentence, 8, f, sizeof f)) {
        parse_float_opt(f, &g.hdop);
    }
    float hmsl = 0.0f, geoid = 0.0f;
    if (nmea_field(sentence, 9, f, sizeof f) && parse_float_opt(f, &hmsl)) {
        g.pos.hmsl_m = hmsl;
    }
    if (nmea_field(sentence, 11, f, sizeof f) && parse_float_opt(f, &geoid)) {
        g.pos.alt_m = hmsl + geoid;
    } else {
        g.pos.alt_m = hmsl;
    }
    /* GGA does not carry hAcc/vAcc; estimate rough horizontal accuracy from HDOP
     * when available so UI accuracy displays remain meaningful. */
    if (isfinite(g.hdop) && g.hdop > 0.0f) {
        const float uere = (g.fix_quality == 4u) ? 0.02f :
                           (g.fix_quality == 5u) ? 0.30f : 2.5f;
        g.pos.hacc_m = g.hdop * uere;
        g.pos.vacc_m = g.pos.hacc_m * 1.5f;
    }

    g.valid = (g.fix_quality > 0u) && lat_ok && lon_ok &&
              (g.pos.lat_deg >= -90.0 && g.pos.lat_deg <= 90.0) &&
              (g.pos.lon_deg >= -180.0 && g.pos.lon_deg <= 180.0);
    *out = g;
    return true;
}

/* ----------------------------------------------------------------- $xxRMC */
bool lc29h_parse_rmc(const char *sentence, lc29h_rmc_t *out)
{
    if (!sentence || !out || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char f[32];
    if (!nmea_field(sentence, 0, f, sizeof f) || strlen(f) != 5u ||
        strcmp(f + 2, "RMC") != 0) {
        return false;
    }
    lc29h_rmc_t r;
    memset(&r, 0, sizeof r);
    r.sog_kn = r.cog_deg = NAN;

    if (nmea_field(sentence, 1, f, sizeof f) && f[0]) {
        r.utc_ms = parse_utc_ms(f);
    }
    bool active = false;
    if (nmea_field(sentence, 2, f, sizeof f)) {
        active = (f[0] == 'A');
    }
    char hemi[4];
    bool lat_ok = false, lon_ok = false;
    if (nmea_field(sentence, 3, f, sizeof f) && nmea_field(sentence, 4, hemi, sizeof hemi)) {
        lat_ok = parse_coord_deg(f, hemi[0], &r.lat_deg);
    }
    if (nmea_field(sentence, 5, f, sizeof f) && nmea_field(sentence, 6, hemi, sizeof hemi)) {
        lon_ok = parse_coord_deg(f, hemi[0], &r.lon_deg);
    }
    if (nmea_field(sentence, 7, f, sizeof f)) { parse_float_opt(f, &r.sog_kn); }
    if (nmea_field(sentence, 8, f, sizeof f)) { parse_float_opt(f, &r.cog_deg); }

    r.valid = active && lat_ok && lon_ok;
    *out = r;
    return true;
}

/* ----------------------------------------------------------------- $xxGSV */
static uint16_t gsv_sv_key(const char *talker, int prn)
{
    if (prn <= 0 || prn > 500) {
        return 0;
    }
    if (strncmp(talker, "GB", 2) == 0 || strncmp(talker, "BD", 2) == 0) {
        return (uint16_t)(prn >= 200 ? prn : (200 + prn));
    }
    if (strncmp(talker, "GA", 2) == 0) {
        return (uint16_t)(prn >= 300 ? prn : (300 + prn));
    }
    if (strncmp(talker, "GL", 2) == 0) {
        return (uint16_t)(prn >= 65 ? prn : (64 + prn));
    }
    if (strncmp(talker, "GQ", 2) == 0) {
        return (uint16_t)(prn >= 192 ? prn : (192 + prn));
    }
    return (uint16_t)prn;
}

bool lc29h_parse_gsv(const char *sentence, lc29h_gsv_t *out)
{
    if (!sentence || !out || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char hdr[16];
    if (!nmea_field(sentence, 0, hdr, sizeof hdr) || strlen(hdr) != 5u ||
        strcmp(hdr + 2, "GSV") != 0) {
        return false;
    }
    lc29h_gsv_t g;
    memset(&g, 0, sizeof g);
    char f[16];
    if (nmea_field(sentence, 1, f, sizeof f) && f[0]) { g.total_msgs = (uint8_t)atoi(f); }
    if (nmea_field(sentence, 2, f, sizeof f) && f[0]) { g.msg_num    = (uint8_t)atoi(f); }
    if (nmea_field(sentence, 3, f, sizeof f) && f[0]) { g.total_sats = (uint8_t)atoi(f); }

    for (int i = 0; i < 4; i++) {
        const int base = 4 + i * 4;
        char f_prn[12], f_el[12], f_az[12], f_cno[12];
        if (!nmea_field(sentence, base, f_prn, sizeof f_prn) || !f_prn[0]) {
            continue;
        }
        /* NMEA 4.11 appends a trailing signal-ID field after the last satellite
         * block; a real satellite slot always has elev/azim/cno fields present. */
        if (!nmea_field(sentence, base + 1, f_el,  sizeof f_el) ||
            !nmea_field(sentence, base + 2, f_az,  sizeof f_az) ||
            !nmea_field(sentence, base + 3, f_cno, sizeof f_cno)) {
            break;
        }
        const uint16_t key = gsv_sv_key(hdr, atoi(f_prn));
        if (key == 0) {
            continue;
        }
        lc29h_gsv_sat_t *s = &g.sat[g.n_sats++];
        s->key  = key;
        s->elev = f_el[0]  ? (int8_t)atoi(f_el)   : 0;
        s->azim = f_az[0]  ? (int16_t)atoi(f_az)  : 0;
        s->cno  = f_cno[0] ? (uint8_t)atoi(f_cno) : 0;
    }
    *out = g;
    return true;
}

/* ------------------------------------------------------------- $PQTMVERNO */
bool lc29h_parse_verno(const char *sentence, char *ver_out, size_t cap)
{
    if (!sentence || !ver_out || cap == 0 || !lc29h_nmea_verify(sentence)) {
        return false;
    }
    char f[64];
    if (!nmea_field(sentence, 0, f, sizeof f) || strcmp(f, "PQTMVERNO") != 0) {
        return false;
    }
    if (!nmea_field(sentence, 1, f, sizeof f) || !f[0]) {
        return false;
    }
    hc_copy_str(ver_out, cap, f);
    return true;
}

/* ------------------------------------------------------------- init table */
const char *const *lc29h_init_cmd_bodies(size_t *out_count)
{
    /* Volatile runtime configuration only (no $PQTMSAVEPAR / $PAIR023 reboot):
     *   - Query firmware version
     *   - Enable $PQTMTAR (v1) at 1x fix rate
     *   - Enable standard NMEA GGA (type 0), GSV (type 3), RMC (type 4) */
    static const char *const kCmds[] = {
        "PQTMVERNO",
        "PQTMCFGMSGRATE,W,PQTMTAR,1,1",
        "PAIR062,0,1",
        "PAIR062,3,1",
        "PAIR062,4,1",
    };
    if (out_count) {
        *out_count = sizeof(kCmds) / sizeof(kCmds[0]);
    }
    return kCmds;
}
