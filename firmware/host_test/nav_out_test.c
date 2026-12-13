/* Codex review 2026-12-04: exercise the real wire encoders with captured IO. */
#include <assert.h>
#include "../main/nav_out.c"
hc_cfg_t g_cfg;
static char wire[1024];
static twai_message_t attitude;
/* Unused hardware setup paths must never be invoked by this encoder test. */
const char *esp_err_to_name(esp_err_t e) { (void)e; return "stub"; }
esp_err_t twai_driver_install(const twai_general_config_t *g, const twai_timing_config_t *t, const twai_filter_config_t *f) { (void)g; (void)t; (void)f; assert(0); return ESP_FAIL; }
esp_err_t twai_start(void) { assert(0); return ESP_FAIL; }
esp_err_t esp_read_mac(uint8_t *m, esp_mac_type_t t) { (void)m; (void)t; assert(0); return ESP_FAIL; }
esp_err_t uart_param_config(uart_port_t p, const uart_config_t *c) { (void)p; (void)c; assert(0); return ESP_FAIL; }
esp_err_t uart_set_pin(uart_port_t p, int t, int r, int s, int c) { (void)p; (void)t; (void)r; (void)s; (void)c; assert(0); return ESP_FAIL; }
esp_err_t uart_driver_install(uart_port_t p, int r, int t, int q, void *h, int f) { (void)p; (void)r; (void)t; (void)q; (void)h; (void)f; assert(0); return ESP_FAIL; }
esp_err_t uart_wait_tx_done(uart_port_t p, uint32_t t) { (void)p; (void)t; assert(0); return ESP_FAIL; }
esp_err_t uart_flush(uart_port_t p) { (void)p; assert(0); return ESP_FAIL; }
esp_err_t uart_set_baudrate(uart_port_t p, uint32_t b) { (void)p; (void)b; assert(0); return ESP_FAIL; }
int uart_read_bytes(uart_port_t p, void *b, uint32_t n, uint32_t t) { (void)p; (void)b; (void)n; (void)t; assert(0); return 0; }
int uart_write_bytes(uart_port_t port, const void *src, size_t n)
{
    (void)port;
    assert(strlen(wire) + n < sizeof wire);
    strncat(wire, src, n);
    return (int)n;
}
esp_err_t twai_transmit(const twai_message_t *m, uint32_t ticks)
{
    (void)ticks;
    if (((m->identifier >> 8) & 0x3ffff) == HC_N2K_PGN_ATTITUDE) attitude = *m;
    return ESP_OK;
}
int main(void)
{
    hc_nav_t n = {0};
    n.valid = true;
    n.src = HC_SRC_GNSS;
    n.heading_true_deg = 270;
    n.heading_mag_deg = NAN;
    n.rot_rads = HC_DEG2RAD; /* one degree per second */
    s_nmea_ok = s_n2k_ok = true;
    hc_nmea0183_tick(&n);
    assert(strstr(wire, "HEROT,60.00,A*") != NULL);
    assert(strstr(wire, "HDM") == NULL);
    hc_n2k_tick(&n, true);
    int16_t yaw = (int16_t)((uint16_t)attitude.data[1] | ((uint16_t)attitude.data[2] << 8));
    assert(fabsf(yaw * 0.0001f * HC_RAD2DEG + 90.0f) < 0.01f);
    wire[0] = 0;
    n.valid = false;
    hc_nmea0183_tick(&n);
    assert(wire[0] == 0);
    n.mag_valid = true;
    n.heading_mag_deg = 42;
    hc_nmea0183_tick(&n);
    assert(strstr(wire, "HEHDM,42.0,M*") != NULL);
    assert(strstr(wire, "HDT") == NULL);
    puts("Codex navigation wire regressions: passed");
    return 0;
}
