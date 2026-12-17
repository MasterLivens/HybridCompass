/**
 * hc_udp.h — UDP telemetry push + UDP command server.
 *
 * Two tiny tasks on top of lwIP; the payload itself is built by hc_tlm.c (pure,
 * unit-tested) so this file is only transport.
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t hc_udp_start(void);

/** Lowest task-stack watermark (words), reported in $HCLXB. Called from the
 *  status reporter, which is the only place holding the task handles. */
void hc_udp_report_stacks(uint32_t min_free_words);

/** Called by the command interface after TLM HOST/PORT/RATE/ON/OFF changed. */
void hc_udp_notify_config_changed(void);

uint32_t hc_udp_tx_packets(void);      /* datagrams sent                     */
uint32_t hc_udp_tx_bytes(void);
uint32_t hc_udp_cmd_count(void);       /* command datagrams answered         */
bool     hc_udp_tlm_running(void);     /* a destination is configured        */

/* Raw magnetometer $HCMAG push alongside normal telemetry ('CAL REC ON').
 * Independent of tlm_enabled: if a destination exists and this is on, the
 * sensor samples ride the same socket once per telemetry cycle. */
void     hc_udp_mag_rec(bool on);
bool     hc_udp_mag_rec_on(void);
