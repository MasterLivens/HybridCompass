/**
 * hc_udp.c — UDP telemetry push + UDP command server.
 *
 * Transport only: every byte of the payload is produced by hc_tlm.c (pure and
 * unit-tested) and every command is executed by hc_cmd.c (also pure). Keeping
 * the sockets in this file means the wire format stays testable without lwIP.
 *
 * Traffic plan at the default 5 Hz (PROTOCOL.md §3):
 *   every push   : $HCLP1 + $HCLPI           (~330 B)
 *   every 2nd    : $HCLXB                     (~200 B)
 *   every 5th    : $HCLS satellite rows       (~1.1 kB, chunked)
 * which is under 3 kB/s - irrelevant next to what the Wi-Fi radio idles at, and
 * small enough that a laptop can log it with a 20-line script.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "esp_event.h"
#include "esp_netif.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "gnss_rx.h"
#include "hc_bsp.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_pps.h"
#include "hc_tlm.h"
#include "hc_types.h"
#include "hc_udp.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "imu_mag.h"
#include "nav_out.h"
#include "solver.h"

static const char *TAG = "tlm";

static volatile bool     s_reopen;
static volatile uint32_t s_pkts, s_bytes, s_cmds, s_stack_free;
static uint8_t s_link_logged = 1;   /* 0 = paused(no link), 1 = paused(no dest), 2 = running */
static bool              s_tlm_task_up;
static bool              s_mag_rec;
static bool              s_cmd_task_up;

uint32_t hc_udp_tx_packets(void) { return s_pkts; }
uint32_t hc_udp_tx_bytes(void)   { return s_bytes; }
void hc_udp_mag_rec(bool on) { s_mag_rec = on; }
bool hc_udp_mag_rec_on(void) { return s_mag_rec; }

uint32_t hc_udp_cmd_count(void)  { return s_cmds; }

bool hc_udp_tlm_running(void)
{
    return g_cfg.tlm_enabled && g_cfg.tlm_rate_hz > 0 && g_cfg.tlm_host[0] != '\0';
}

void hc_udp_notify_config_changed(void)
{
    s_reopen = true;
}

void hc_udp_report_stacks(uint32_t min_free_words)
{
    s_stack_free = min_free_words;
}

/* --------------------------------------------------------------- snapshot */
/** Is this dotted quad on the network our own active interface serves?
 *
 *  Only used to decide whether a stored telemetry destination still makes sense
 *  after a role switch: a station joining our hotspot is on it, the office laptop
 *  remembered from when we were a station is not. */
static bool host_on_our_net(const char *host)
{
    hc_wifi_stat_t w;
    hc_wifi_status(&w);
    struct in_addr t;
    if (host == NULL || host[0] == '\0' || inet_pton(AF_INET, host, &t) != 1) {
        return false;
    }
    const uint32_t h = t.s_addr;
    if (inet_pton(AF_INET, w.ip, &t) != 1) {
        return false;
    }
    const uint32_t ip = t.s_addr;
    if (inet_pton(AF_INET, w.mask, &t) != 1) {
        return false;
    }
    const uint32_t mask = t.s_addr;
    return (h & mask) == (ip & mask);
}

static void fill_nav(hc_tlm_nav_t *t, uint32_t seq)
{
    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();
    const hc_sensor_stat_t *s = hc_sensors_status();

    t->seq = seq;
    t->t_us = esp_timer_get_time();
    t->hdg_true_deg = n.heading_true_deg;
    t->hdg_mag_deg  = n.heading_mag_deg;
    t->rot_degs     = n.rot_rads * HC_RAD2DEG;
    t->roll_deg     = n.roll_deg;
    t->pitch_deg    = n.pitch_deg;
    t->src          = (int)n.src;
    t->valid        = n.valid;
    t->fix          = d.fix;
    t->mag_valid    = n.mag_valid;
    t->decl_set     = n.declination_set;

    t->rms_cycles       = d.rms_cycles;
    t->dd_sigma_cycles  = d.dd_sigma_cycles;
    t->worst_res_cycles = d.worst_res_cycles;
    t->nsat    = d.n_sat;
    t->ndd     = d.n_dd;
    t->nchan   = d.n_chan_in;
    t->n_inlier  = d.n_inlier;
    t->n_outlier = d.n_outlier;
    t->n_ch_in   = d.n_chan_in;
    t->n_ch_snr  = d.n_snr_ok;
    t->n_ch_pair = d.n_pair_ok;
    t->n_ch_geo  = d.n_geo_ok;
    t->n_ch_elev = d.n_elev_ok;

    t->mag_hdg_deg = d.mag_heading_raw_deg;
    t->mag_temp_c  = s->mag_temp_c;
    t->b_norm_uT = sqrtf(s->mag_last[0] * s->mag_last[0] +
                         s->mag_last[1] * s->mag_last[1] +
                         s->mag_last[2] * s->mag_last[2]);
    /* A 5 Hz extra I2C read on top of the 100 Hz task is negligible, and it is
     * the only way to see the raw rates that the EKF actually consumed. */
    hc_imu_read(t->acc, t->gyro);
    t->mag[0] = s->mag_last[0];
    t->mag[1] = s->mag_last[1];
    t->mag[2] = s->mag_last[2];
}

static void fill_dbg(hc_tlm_dbg_t *d)
{
    const hc_sensor_stat_t *s = hc_sensors_status();
    const hc_pps_stat_t *p1 = hc_pps_status(0), *p2 = hc_pps_status(1);
    for (int a = 0; a < 2; a++) {
        d->rx_bytes[a]   = g_gnss[a].n_bytes;
        d->raw_epochs[a] = g_gnss[a].n_raw;
        d->ckerr[a]      = g_gnss[a].n_ckerr;
        d->drop[a]       = g_gnss[a].rx.n_lenerr + g_gnss[a].rx.n_over;
    }
    d->n2k_tx  = hc_n2k_tx_frames();
    d->n2k_err = hc_n2k_tx_errors();
    d->nmea0183_tx = hc_nmea0183_tx_lines();
    d->imu_err = s->n_imu_read_err;
    d->mag_err = s->n_mag_read_err;
    d->pps_edges[0] = p1->n_edges;
    d->pps_edges[1] = p2->n_edges;
    d->pps_jitter_ns[0] = p1->jitter_ns;
    d->pps_jitter_ns[1] = p2->jitter_ns;
    d->pps_skew_ns = (int32_t)p1->skew_ns;
    float vin = 0.0f;
    d->vin_V = hc_bsp_read_vin(&vin) ? vin : NAN;
    d->stack_free_words = s_stack_free;
    d->wifi_rssi = hc_wifi_rssi();
    d->web_clients = hc_web_client_count();
    d->wifi_mode = (uint8_t)hc_wifi_mode();
    d->ap_sta = (d->wifi_mode == HC_WIFI_AP) ? (uint8_t)hc_wifi_ap_client_count() : 0u;

    /* RF health per antenna. This snapshot is a ~5 kB copy, which is why it is
     * taken for the 0.5 Hz debug packet only, never on the 5 Hz nav packet. */
    static hc_epoch_t ep;
    for (int a = 0; a < 2; a++) {
        d->n_chan[a] = d->best_cno[a] = d->best_snr[a] = 0;
        if (!hc_gnss_snapshot(a, &ep)) {
            continue;
        }
        d->n_chan[a] = (uint32_t)ep.nchan;
        for (int i = 0; i < ep.ngeo; i++) {
            if (ep.geo[i].cno <= 63u && ep.geo[i].cno > d->best_cno[a]) {
                d->best_cno[a] = ep.geo[i].cno;
            }
        }
        for (int j = 0; j < ep.nchan; j++) {
            if (ep.chan[j].snr <= 63u && ep.chan[j].snr > d->best_snr[a]) {
                d->best_snr[a] = ep.chan[j].snr;
            }
        }
    }
}

/** Merge the 0x01 0x30 look angles with the 0x02 0x57 channel rows. */
static int fill_svs(hc_tlm_sv_t *sv, int cap, int ant)
{
    static hc_epoch_t ep;               /* ~5 kB, never on a task stack */
    if (!hc_gnss_snapshot(ant, &ep)) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < ep.ngeo && n < cap; i++) {
        sv[n].sv = ep.geo[i].key;
        sv[n].elev = ep.geo[i].elev;
        sv[n].azim = ep.geo[i].azim;
        sv[n].cno  = ep.geo[i].cno;
        sv[n].pseudrange_m_km = (float)(ep.geo[i].pseudorange / 1000.0);
        sv[n].snr = 0;
        sv[n].lock = 0;
        sv[n].sig = 0;
        sv[n].carr_frac = NAN;
        for (int j = 0; j < ep.nchan; j++) {
            if (ep.chan[j].key == ep.geo[i].key) {
                sv[n].snr = ep.chan[j].snr;
                sv[n].lock = ep.chan[j].lock;
                sv[n].sig = ep.chan[j].sig;
                sv[n].carr_frac = ep.chan[j].carr_frac;
                break;
            }
        }
        n++;
    }
    return n;
}

/* ---------------------------------------------------------- telemetry task */
static void tlm_task(void *arg)
{
    (void)arg;
    int sock = -1;
    struct sockaddr_in dst;
    char *pkt = heap_caps_malloc(HC_TLM_DATAGRAM_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    hc_tlm_sv_t *svs = heap_caps_malloc(sizeof(hc_tlm_sv_t) * HC_MAX_SV,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pkt || !svs) {
        ESP_LOGE(TAG, "no memory for the telemetry buffer - push disabled");
        s_tlm_task_up = false;
        vTaskDelete(NULL);
        return;
    }

    uint32_t seq = 0;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;

    for (;;) {
        const TickType_t loop_start = xTaskGetTickCount();
        if (s_reopen) {
            s_reopen = false;
            if (sock >= 0) {
                lwip_close(sock);
                sock = -1;
            }
        }
        /* No destination, or no IP path at all: stay idle but alive, so a later
         * 'TLM HOST=...' or a Wi-Fi association takes effect without a reboot.
         * Sending into a down interface would fail with EHOSTUNREACH five times a
         * second, which is log spam rather than diagnosis. */
        const bool want = hc_udp_tlm_running();
        const bool link = hc_wifi_ready();
        if (!want || !link) {
            if (want && s_link_logged != 0) {
                s_link_logged = 0;
                ESP_LOGW(TAG, "telemetry paused: %s - see NET / IP",
                         hc_wifi_radio_up()
                             ? "the radio is up but there is nowhere to send (no TLM HOST= and "
                               "no station on our AP)"
                             : "no IP path (station down, or the radio never came up)");
            } else if (!want && s_link_logged != 1) {
                s_link_logged = 1;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (sock < 0) {
            sock = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock < 0) {
                ESP_LOGE(TAG, "socket() failed (%d)", errno);
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
        }
        /* Destination: an explicit host wins - except in AP role, where the only
         * peer that can answer is a station sitting on our own hotspot network.
         * A destination stored while the box was a station (the office laptop) is
         * simply not reachable once it becomes the access point, and pushing at it
         * five times a second would be silence, not diagnosis. Left empty in AP
         * role, the target is the station that just joined, which makes 'join the
         * AP, run udp_tool.py listen' the entire bench setup. */
        char host[HC_CFG_HOST_MAX];
        const bool ap_role = (hc_wifi_mode() == HC_WIFI_AP);
        if (g_cfg.tlm_host[0] != '\0' && (!ap_role || host_on_our_net(g_cfg.tlm_host))) {
            hc_copy_str(host, sizeof host, g_cfg.tlm_host);
        } else {
            char ip[16];
            if (!hc_wifi_first_client(ip, sizeof ip)) {
                if (s_link_logged != 3) {
                    s_link_logged = 3;
                    ESP_LOGW(TAG, "telemetry has no reachable destination and no station is on "
                                  "our AP (TLM HOST=192.168.1.20 pins one; TLM HOST= clears it)");
                }
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            hc_copy_str(host, sizeof host, ip);
            if (g_cfg.tlm_host[0] != '\0' && s_link_logged != 4) {
                s_link_logged = 4;
                ESP_LOGW(TAG, "AP role: the stored TLM HOST='%s' is not on the hotspot's own "
                              "network - pushing to the station that joined (%s) instead. "
                              "TLM HOST= clears it.", g_cfg.tlm_host, ip);
            }
        }
        if (s_link_logged != 2) {
            s_link_logged = 2;
            ESP_LOGI(TAG, "telemetry running -> %s:%u at %u Hz", host,
                     (unsigned)g_cfg.tlm_port, (unsigned)g_cfg.tlm_rate_hz);
        }
        dst.sin_port = htons(g_cfg.tlm_port);
        if (inet_pton(AF_INET, host, &dst.sin_addr) != 1) {
            static bool warned;
            if (!warned) {
                warned = true;
                ESP_LOGW(TAG, "telemetry host '%s' is not a dotted IPv4 quad - push paused "
                              "(TLM HOST=192.168.1.20)", host);
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        const uint32_t this_seq = ++seq;
        hc_tlm_nav_t nav;
        memset(&nav, 0, sizeof nav);
        fill_nav(&nav, this_seq);

        /* 0) calibration recorder: raw mag samples ride the telemetry cycle
         * while 'CAL REC ON' is armed, so host_test/mag_record.py can archive
         * one rotation and re-fit the ellipsoid offline forever after. */
        if (s_mag_rec) {
            const int nm = hc_tlm_build_mag(this_seq, nav.t_us, nav.mag, pkt,
                                            HC_TLM_DATAGRAM_MAX);
            if (nm > 0) {
                lwip_sendto(sock, pkt, (size_t)nm, 0,
                            (struct sockaddr *)&dst, sizeof dst);
            }
        }

        /* 1) navigation + IMU */
        const int n1 = hc_tlm_build_nav(&nav, pkt, HC_TLM_DATAGRAM_MAX);
        if (n1 > 0) {
            const int sent = lwip_sendto(sock, pkt, (size_t)n1, 0,
                                         (struct sockaddr *)&dst, sizeof dst);
            if (sent > 0) {
                s_pkts++;
                s_bytes += (uint32_t)sent;
            } else {
                ESP_LOGW(TAG, "sendto %s:%u failed (%d) - is the Wi-Fi link up?",
                         host, (unsigned)g_cfg.tlm_port, errno);
            }
        }

        /* 2) debug counters, every other push */
        if ((this_seq % 2u) == 0) {
            hc_tlm_dbg_t dbg;
            memset(&dbg, 0, sizeof dbg);
            fill_dbg(&dbg);
            const int n2 = hc_tlm_build_dbg(&dbg, pkt, HC_TLM_DATAGRAM_MAX);
            if (n2 > 0) {
                const int sent = lwip_sendto(sock, pkt, (size_t)n2, 0,
                                             (struct sockaddr *)&dst, sizeof dst);
                if (sent > 0) {
                    s_pkts++;
                    s_bytes += (uint32_t)sent;
                }
            }
        }

        /* 3) the satellite table once per second - it is the thing people actually
         *    want to see, and it is far too chatty to push at 5 Hz */
        if ((this_seq % 5u) == 0) {
            const int nsv = fill_svs(svs, HC_MAX_SV, 0);
            if (nsv > 0) {
                /* One datagram cannot hold 20+ rows, and always sending the first
                 * rows would hide half the sky forever: push a rotating window so
                 * every SV appears within a couple of seconds. */
                static int offset;
                if (offset >= nsv) {
                    offset = 0;
                }
                const int win = (nsv > 12) ? ((nsv + 1) / 2) : nsv;
                const int cnt = (win < nsv - offset) ? win : (nsv - offset);
                const int n3 = hc_tlm_build_svs(svs + offset, cnt, 4, this_seq, pkt,
                                                HC_TLM_DATAGRAM_MAX);
                offset += cnt;
                if (n3 > 0) {
                    const int sent = lwip_sendto(sock, pkt, (size_t)n3, 0,
                                                 (struct sockaddr *)&dst, sizeof dst);
                    if (sent > 0) {
                        s_pkts++;
                        s_bytes += (uint32_t)sent;
                    }
                }
            }
        }

        const uint32_t hz = g_cfg.tlm_rate_hz ? g_cfg.tlm_rate_hz : 1u;
        const TickType_t period = pdMS_TO_TICKS(1000u / hz);
        const TickType_t spent = xTaskGetTickCount() - loop_start;
        if (period > 0 && spent < period) {
            vTaskDelay(period - spent);
        }
    }
}

/* ------------------------------------------------------------ command task */
static void cmd_task(void *arg)
{
    (void)arg;
    char rx[256];
    char *tx = heap_caps_malloc(HC_CMD_REPLY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tx) {
        ESP_LOGE(TAG, "no memory for command replies");
        s_cmd_task_up = false;
        vTaskDelete(NULL);
        return;
    }

    for (;;) {
        if (g_cfg.cmd_port == 0) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        const int sock = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock < 0) {
            ESP_LOGE(TAG, "cmd socket() failed (%d)", errno);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        int one = 1;
        lwip_setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in me = { 0 };
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = htonl(INADDR_ANY);
        me.sin_port = htons(g_cfg.cmd_port);
        if (lwip_bind(sock, (struct sockaddr *)&me, sizeof me) < 0) {
            ESP_LOGE(TAG, "bind udp/%u failed (%d)", (unsigned)g_cfg.cmd_port, errno);
            lwip_close(sock);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        ESP_LOGI(TAG, "command server listening on udp/%u", (unsigned)g_cfg.cmd_port);

        while (1) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            const int n = lwip_recvfrom(sock, rx, sizeof rx - 1, 0,
                                        (struct sockaddr *)&from, &fl);
            if (n <= 0) {
                break;                       /* socket died: rebuild it */
            }
            rx[n] = '\0';
            const int w = hc_cmd_exec(rx, tx, HC_CMD_REPLY_MAX);
            if (w > 0) {
                lwip_sendto(sock, tx, (size_t)w, 0, (struct sockaddr *)&from, sizeof from);
                s_cmds++;
                ESP_LOGI(TAG, "cmd from %s:%u: %.48s",
                         inet_ntoa(from.sin_addr), (unsigned)ntohs(from.sin_port), rx);
            }
        }
        lwip_close(sock);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

esp_err_t hc_udp_start(void)
{
    s_reopen = true;

    /* lwIP must exist before socket() works. esp_netif_init() is idempotent, and
     * the default event loop may already have been created by the Wi-Fi station,
     * so neither call is allowed to be fatal here. */
    if (esp_netif_init() != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_init failed - telemetry and command server disabled");
        return ESP_FAIL;
    }
    const esp_err_t loop = esp_event_loop_create_default();
    if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_event_loop_create_default failed (%s) - continuing anyway",
                 esp_err_to_name(loop));
    }
    if (g_cfg.tlm_enabled) {
        if (g_cfg.tlm_host[0] == '\0') {
            ESP_LOGW(TAG, "telemetry push armed but no destination: "
                          "send 'TLM HOST=192.168.1.20 PORT=18100 RATE=5 ON'");
        }
        if (xTaskCreatePinnedToCore(tlm_task, "tlm", 4096, NULL, 6, NULL, 0) == pdPASS) {
            s_tlm_task_up = true;
        }
    }
    if (g_cfg.cmd_port) {
        if (xTaskCreatePinnedToCore(cmd_task, "hccmd", 4096, NULL, 7, NULL, 0) == pdPASS) {
            s_cmd_task_up = true;
        }
    }
    ESP_LOGI(TAG, "UDP: telemetry %s (-> %s:%u @%u Hz), commands %s (udp/%u)",
             s_tlm_task_up ? "on" : "off",
             g_cfg.tlm_host[0] ? g_cfg.tlm_host : "(unset)", (unsigned)g_cfg.tlm_port,
             (unsigned)g_cfg.tlm_rate_hz,
             s_cmd_task_up ? "on" : "off", (unsigned)g_cfg.cmd_port);
    hc_web_report_udp(s_tlm_task_up || s_cmd_task_up, g_cfg.cmd_port);
    return ESP_OK;
}
