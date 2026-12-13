/* Codex 2026-12-05: real capture ring, overflow, lease and short buffers. */
#include <stdio.h>
#include <string.h>
#include "hc_capture.h"
static int64_t now = 1000000;
int64_t esp_timer_get_time(void) { return now; }
static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)
int main(void)
{
    char out[1200];
    uint8_t bytes[512];
    memset(bytes, 0xAB, sizeof bytes);
    hc_pps_stat_t p = {.last_edge_us=900000, .n_edges=9, .locked=true};
    CHECK(hc_capture_init() == ESP_OK);
    hc_capture_push(0, bytes, 512, now, &p);
    hc_capture_command("READ", out, sizeof out);
    CHECK(!strcmp(out, "RAWEMPTY\r\n"));
    hc_capture_command("ON", out, sizeof out);
    CHECK(strstr(out, "on=1"));
    for (int i = 0; i < 33; i++) { hc_capture_push(0, bytes, 512, now+i, &p); }
    hc_capture_command("STATUS", out, sizeof out);
    CHECK(strstr(out, "queued=32 a1_seq=33 a1_drop=1"));
    CHECK(hc_capture_command("READ", out, 2) == 1); /* not consumed */
    int n = hc_capture_command("READ", out, sizeof out);
    CHECK(n == (int)strlen(out) && n < 1200);
    CHECK(strstr(out, "RAW1 1 1 1000000 900000 9 1 0 512 ") == out);
    hc_capture_push(0, bytes, 1, now, &p);
    for (int i = 0; i < 31; i++) { hc_capture_command("READ", out, sizeof out); }
    hc_capture_command("READ", out, sizeof out);
    CHECK(strstr(out, "RAW1 1 34 1000000 900000 9 1 1 1 AB ") == out);
    now += 31000000;
    hc_capture_push(1, bytes, 1, now, &p);
    hc_capture_command("STATUS", out, sizeof out);
    CHECK(strstr(out, "on=0") && strstr(out, "a2_seq=0"));
    hc_capture_command("ON", out, sizeof out);
    hc_capture_push(1, bytes, 1, now, NULL);
    hc_capture_command("OFF", out, sizeof out);
    hc_capture_command("READ", out, sizeof out);
    CHECK(strstr(out, "RAW1 2 1 32000000 0 0 0 0 1 AB ") == out);
    CHECK(hc_capture_command("STATUS", NULL, 0) == 0);
    printf("raw capture: %d failures\n", fails);
    return fails ? 1 : 0;
}
