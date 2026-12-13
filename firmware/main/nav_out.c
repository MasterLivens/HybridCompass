/**
 * nav_out.c — NMEA2000 (TWAI) + NMEA0183 (RS-422) transmitters.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The legacy (v5.x-compatible) TWAI driver still exists in ESP-IDF v6.x but is
 * flagged deprecated there; we keep it so the same source builds on v5.3..v6.x. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#include "driver/twai.h"
#pragma GCC diagnostic pop
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_board.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "nav_out.h"

static const char *TAG = "navout";

/* ------------------------------------------------------------ NMEA2000 */
static bool     s_n2k_ok;
static uint32_t s_n2k_tx, s_n2k_err;
static uint8_t  s_sid;
static uint64_t s_iso_name;

/* IDF renamed the 29-bit-id flag (ide -> extd) in v5.4 and the buffered-length
 * out-parameter type (int* -> size_t*) in v6.0. */
#if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
#define HC_TWAI_SET_EXTD(m) ((m).extd = 1u)
#else
#define HC_TWAI_SET_EXTD(m) ((m).ide = 1u)
#endif

#define ANGLE_RES      (1.0e-4f)
#define ROT_RES        (3.125e-8)      /* 1/32 of a millionth rad/s */
#define ANGLE_NULL16   0xFFFFu
#define ROT_NULL32     0xFFFFFFFFu

/**
 * 29-bit identifier per ISO 11783 / NMEA 2000:
 *   bits 28:26 priority | bit25 EDP=0 | bit24 DP | 23:16 PF | 15:8 PS | 7:0 SA
 * PDU1 (PF < 240) puts the destination address in PS; for PDU2 the PGN's low
 * byte lives in PS and the destination is implicit (broadcast).
 */
static uint32_t n2k_make_id(uint8_t prio, uint32_t pgn, uint8_t dst, uint8_t src)
{
    const uint32_t pf = (pgn >> 8) & 0xFFu;
    uint32_t id = (uint32_t)src & 0xFFu;
    if (pf < 240u) {
        id |= (uint32_t)(dst & 0xFFu) << 8;
    }
    id |= (pgn & 0x3FFFFu) << 8;
    id |= (uint32_t)(prio & 7u) << 26;
    return id & 0x1FFFFFFFu;
}

static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static bool n2k_send(uint8_t prio, uint32_t pgn, const uint8_t *data, uint8_t len)
{
    if (!s_n2k_ok) {
        return false;
    }
    twai_message_t m = { 0 };
    m.identifier = n2k_make_id(prio, pgn, 0xFFu, g_cfg.n2k_src_addr);
    HC_TWAI_SET_EXTD(m);
    m.data_length_code = len;
    memcpy(m.data, data, len);

    const esp_err_t e = twai_transmit(&m, pdMS_TO_TICKS(20));
    if (e != ESP_OK) {
        s_n2k_err++;
        return false;
    }
    s_n2k_tx++;
    return true;
}

esp_err_t hc_n2k_init(void)
{
#if !CONFIG_HC_ENABLE_N2K
    ESP_LOGW(TAG, "NMEA2000 disabled in Kconfig");
    return ESP_OK;
#else
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PIN_CAN_TX, PIN_CAN_RX,
                                                          TWAI_MODE_NORMAL);
    g.tx_queue_len = 32;
    g.rx_queue_len = 8;          /* must stay > 0: the driver rejects a zero RX queue */
    const twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();
    const twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    const esp_err_t ins = twai_driver_install(&g, &t, &f);
    if (ins != ESP_OK) {
        ESP_LOGE(TAG, "twai_driver_install: %s (tx=GPIO%d rx=GPIO%d)", esp_err_to_name(ins),
                 PIN_CAN_TX, PIN_CAN_RX);
        return ins;
    }
    ESP_RETURN_ON_ERROR(twai_start(), TAG, "twai start");
    s_n2k_ok = true;

    /* Basic ISO 11783 address claim (PGN 60928, priority 6, PDU1).
     * NAME: 21-bit identity from the MAC, unregistered manufacturer code.
     * A full claim arbitration (name-vs-name priority) is an M5 refinement. */
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);   /* only used as a unique identity seed */
    s_iso_name = ((uint64_t)mac[0] << 40) | ((uint64_t)mac[1] << 32) |
                 ((uint64_t)mac[2] << 24) | ((uint64_t)mac[3] << 16) |
                 ((uint64_t)mac[4] << 8)  | (uint64_t)mac[5];
    uint8_t claim[8];
    for (int i = 0; i < 8; i++) {
        claim[i] = (uint8_t)(s_iso_name >> (8 * i));
    }
    n2k_send(6, HC_N2K_PGN_ADDR_CLM, claim, 8);
    ESP_LOGI(TAG, "TWAI up @250 kbit/s, SA=%u, NAME=%010llX",
             g_cfg.n2k_src_addr, (unsigned long long)s_iso_name);
    return ESP_OK;
#endif
}

bool hc_n2k_enabled(void) { return s_n2k_ok; }
uint32_t hc_n2k_tx_frames(void) { return s_n2k_tx; }
uint32_t hc_n2k_tx_errors(void) { return s_n2k_err; }

void hc_n2k_tick(const hc_nav_t *nav, bool send_attitude)
{
    if (!s_n2k_ok || !nav) {
        return;
    }
    const uint8_t sid = ++s_sid;

    /* ---- PGN 127250 Vessel Heading ------------------------------------- */
    if (nav->valid || nav->mag_valid) { /* Codex review 2026-12-04: magnetic-only operation. */
        uint8_t d[8];
        d[0] = sid;
        const bool use_true = nav->valid && ((nav->src == HC_SRC_GNSS) ||
                              (nav->src == HC_SRC_EKF)  ||
                              (nav->src == HC_SRC_MAG && nav->declination_set));
        const float ang = (use_true ? nav->heading_true_deg : nav->heading_mag_deg)
                          * HC_DEG2RAD;
        if (isfinite(ang)) {
            put_le16(&d[1], (uint16_t)lroundf(ang / ANGLE_RES));
        } else {
            put_le16(&d[1], ANGLE_NULL16);
        }
        put_le16(&d[3], ANGLE_NULL16);        /* deviation: not measured */
        put_le16(&d[5], g_cfg.declination_set
                            ? (uint16_t)lroundf(g_cfg.declination_deg * HC_DEG2RAD / ANGLE_RES)
                            : ANGLE_NULL16);  /* variation */
        d[7] = (uint8_t)(use_true ? 0xFCu : 0xFDu);   /* bits1:0 reference: 0=true, 1=magnetic */
        n2k_send(6, HC_N2K_PGN_HEADING, d, 8);
    }

    /* ---- PGN 127251 Rate of Turn --------------------------------------- */
    if (nav->valid && isfinite(nav->rot_rads)) {
        uint8_t d[8];
        d[0] = sid;
        put_le32(&d[1], (uint32_t)(int32_t)lroundf(nav->rot_rads / (float)ROT_RES));
        d[5] = 0xFF; d[6] = 0xFF; d[7] = 0xFF;
        n2k_send(6, HC_N2K_PGN_ROT, d, 8);
    }

    /* ---- PGN 127257 Attitude (1 Hz) ------------------------------------ */
    if (send_attitude && nav->valid && isfinite(nav->heading_true_deg)) {
        uint8_t d[8];
        d[0] = sid;
        /* Codex review 2026-12-04: yaw uses signed radians, not 0..2*pi. */
        put_le16(&d[1], (uint16_t)(int16_t)lroundf(hc_wrap180f(nav->heading_true_deg) * HC_DEG2RAD / ANGLE_RES));
        put_le16(&d[3], (uint16_t)(int16_t)lroundf(nav->pitch_deg * HC_DEG2RAD / ANGLE_RES));
        put_le16(&d[5], (uint16_t)(int16_t)lroundf(nav->roll_deg * HC_DEG2RAD / ANGLE_RES));
        d[7] = 0xFF;
        n2k_send(3, HC_N2K_PGN_ATTITUDE, d, 8);
    }
}

/* ------------------------------------------------------------ NMEA0183 */
static bool     s_nmea_ok;
static uint32_t s_nmea_tx, s_nmea_rx;
static uint32_t s_nmea_cmd;      /* command lines answered on this port */
static uart_port_t s_nmea_port = HC_NMEA0183_UART;
static char     s_gga[120];
static uint32_t s_nmea_baud;      /* what the installed driver runs at right now */
static bool     s_gga_new;      /* emit each fix once, not at the HDT rate */

esp_err_t hc_nmea0183_init(uint32_t baud)
{
#if !CONFIG_HC_ENABLE_NMEA0183
    ESP_LOGW(TAG, "NMEA0183 disabled in Kconfig");
    return ESP_OK;
#else
    uart_config_t uc = {
        .baud_rate = (int)baud,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(uart_param_config(s_nmea_port, &uc), TAG, "param");
    ESP_RETURN_ON_ERROR(uart_set_pin(s_nmea_port, PIN_NMEA_TX, PIN_NMEA_RX,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        TAG, "pins");
    ESP_RETURN_ON_ERROR(uart_driver_install(s_nmea_port, 1024, 512, 0, NULL, 0),
                        TAG, "install");
    s_nmea_ok = true;
    s_nmea_baud = baud;
    ESP_LOGI(TAG, "NMEA0183 (RS-422) up @ %lu bps on GPIO%d/GPIO%d",
             (unsigned long)baud, PIN_NMEA_TX, PIN_NMEA_RX);
    return ESP_OK;
#endif
}

#if CONFIG_HC_ENABLE_NMEA0183
esp_err_t hc_nmea0183_set_baud(uint32_t baud)
{
    /* Same limits as the 'SET BAUD0183=' command; the RS-422 part and the
     * receiving plotter are both fine anywhere in this range. */
    if (!s_nmea_ok || baud < 1200u || baud > 115200u) {
        return ESP_ERR_NOT_FOUND;
    }
    /* Re-timing a port that still has bits on the wire garbles whatever is in
     * flight, so let the TX FIFO drain and drop the RX side before switching. */
    uart_wait_tx_done(s_nmea_port, pdMS_TO_TICKS(500));
    uart_flush(s_nmea_port);
    const esp_err_t e = uart_set_baudrate(s_nmea_port, baud);
    if (e == ESP_OK) {
        s_nmea_baud = baud;
        ESP_LOGI(TAG, "NMEA0183 line rate set to %lu bit/s (no reboot needed)",
                 (unsigned long)baud);
    }
    return e;
}

uint32_t hc_nmea0183_baud(void) { return s_nmea_baud; }
#else
esp_err_t hc_nmea0183_set_baud(uint32_t baud) { (void)baud; return ESP_ERR_NOT_FOUND; }
uint32_t  hc_nmea0183_baud(void) { return 0; }
#endif

bool hc_nmea0183_enabled(void) { return s_nmea_ok; }
uint32_t hc_nmea0183_tx_lines(void) { return s_nmea_tx; }

uint32_t hc_nmea0183_rx_bytes(void) { return s_nmea_rx; }
uint32_t hc_nmea0183_cmd_count(void) { return s_nmea_cmd; }

/* Drain the RX ring of the 0183 UART. Nobody else ever reads this port, so without
 * this the ring just fills up and the '0183 rx=' counter saturates at the buffer
 * size - which hides whether the wire is actually carrying anything. Called from the
 * navout task (a few tens of Hz), which is frequent enough for typed text.
 *
 * With CONFIG_HC_CMD_ENABLE_0183 the bytes are also assembled into command lines:
 * type 'STAT' + CR on GPIO39, read the answer on GPIO40. Only lines that start with a
 * known verb are consumed, so a real NMEA source on the bus is left alone. */
void hc_nmea0183_poll(void)
{
    if (!s_nmea_ok) {
        return;
    }

    uint8_t b[64];
    const int n = uart_read_bytes(s_nmea_port, b, sizeof b, 0);
    if (n <= 0) {
        return;
    }
    s_nmea_rx += (uint32_t)n;

#if CONFIG_HC_CMD_ENABLE_0183
    static char line[128];
    static char rep[HC_CMD_REPLY_MAX];
    static size_t ln;

    for (int i = 0; i < n; i++) {
        const char c = (char)b[i];
        if (c == '\r' || c == '\n') {
            line[ln] = '\0';
            if (ln > 0 && hc_cmd_looks_like_command(line)) {
                /* Counted BEFORE the reply is built: 'STAT bus' answers with
                 * cmd=N, and the reply you are reading is command N. Counting it
                 * afterwards made every answer report one fewer command. */
                s_nmea_cmd++;        /* not navigation output: counted apart */
                const int w = hc_cmd_exec(line, rep, sizeof rep);
                uart_write_bytes(s_nmea_port, rep, (size_t)w);
                uart_wait_tx_done(s_nmea_port, pdMS_TO_TICKS(100));
            }
            ln = 0;
            continue;
        }
        if (c >= 0x20 && c < 0x7f && ln + 1u < sizeof line) {
            line[ln++] = c;
        } else if (ln + 1u >= sizeof line) {
            ln = 0;                       /* over-long line: drop it */
        }
    }
#endif
}

void hc_nmea0183_set_gga(const char *gga)
{
    if (!gga) {
        s_gga[0] = 0;
        return;
    }
    /* keep only the body (no '$', no checksum): nmea_emit() re-computes them */
    const char *body = (gga[0] == '$') ? (gga + 1) : gga;
    const char *star = strchr(body, '*');
    const size_t n = star ? (size_t)(star - body) : strlen(body);
    if (n >= sizeof s_gga) {
        s_gga[0] = 0;
        return;
    }
    memcpy(s_gga, body, n);
    s_gga[n] = 0;
    s_gga_new = true;
}

/** body excludes '$'; appends the checksum and CRLF. */
static void nmea_emit(const char *body)
{
    if (!s_nmea_ok || !body) {
        return;
    }
    uint8_t cs = 0;
    for (const char *p = body; *p; p++) {
        cs ^= (uint8_t)*p;
    }
    char line[128];
    const int n = snprintf(line, sizeof line, "$%s*%02X\r\n", body, cs);
    if (n <= 0 || (size_t)n >= sizeof line) {
        return;
    }
    if (uart_write_bytes(s_nmea_port, line, (size_t)n) == n) {
        s_nmea_tx++;
    }
}

void hc_nmea0183_tick(const hc_nav_t *nav)
{
    if (!s_nmea_ok || !nav) {
        return;
    }
    char body[96];

    /* --- SPEC §5.2 #1: HDT requires a legal true-heading source ------- */
    if (nav->valid && isfinite(nav->heading_true_deg)) {
        snprintf(body, sizeof body, "HEHDT,%.1f,T", (double)nav->heading_true_deg);
        nmea_emit(body);
    }

    /* Magnetic heading is always legal when the magnetometer chain is good,
     * and MUST be used when no variation is configured. */
    if ((nav->valid || nav->mag_valid) && isfinite(nav->heading_mag_deg)) { /* Codex review 2026-12-04 */
        snprintf(body, sizeof body, "HEHDM,%.1f,M", (double)nav->heading_mag_deg);
        nmea_emit(body);
    }

    if (nav->valid && isfinite(nav->rot_rads)) {
        snprintf(body, sizeof body, "HEROT,%.2f,A",
                 (double)(nav->rot_rads * HC_RAD2DEG * 60.0f)); /* Codex review 2026-12-04: degrees/minute. */
        nmea_emit(body);
    }

    if (s_gga[0] && s_gga_new) {
        /* The receiver's position arrives at 1 Hz while this task runs at the HDT
         * rate: emitting on every tick would put the same fix on the wire ten
         * times a second and bury the heading sentences. */
        nmea_emit(s_gga);
        s_gga_new = false;
    }
}
