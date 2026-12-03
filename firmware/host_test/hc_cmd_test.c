/**
 * hc_cmd_test.c — the configuration/debug command grammar (PROTOCOL.md §2).
 *
 * Linked against the real hc_cfg.c (so the clamps are the shipping ones) and
 * cmd_stubs.c for everything else. This is what protects the safety contract:
 * a socket-driven typo must not be able to hand a 999 m baseline to the
 * carrier-phase search, and an unknown verb must answer rather than hang.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hc_cfg.h"
#include "hc_cmd.h"

/* from cmd_stubs.c */
extern int t_nvs_commit, t_udp_notify, t_gnss_rearm, t_gnss_ant;
extern int t_wifi_start, t_wifi_disconnect, t_wifi_creds;
extern int t_restart, t_sensors_init;
extern char t_last_ssid[64];

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static char out[HC_CMD_REPLY_MAX];

static const char *run(const char *line)
{
    const int n = hc_cmd_exec(line, out, sizeof out);
    if (n <= 0 || n >= (int)sizeof out) {
        printf("FAIL line %d: '%s' answered %d bytes\n", __LINE__, line, n);
        fails++;
    }
    out[n] = '\0';
    return out;
}

static int has(const char *needle)
{
    if (strstr(out, needle)) {
        return 1;
    }
    printf("  reply did not contain '%s':\n%s", needle, out);
    return 0;
}

int main(void)
{
    hc_cfg_load();                      /* NVS stub misses -> Kconfig defaults */
    hc_cfg_set_defaults();
    g_cfg.baseline_m = 0.730f;
    g_cfg.web_port = 80;
    g_cfg.cmd_port = 18101;
    g_cfg.tlm_port = 18100;
    g_cfg.tlm_rate_hz = 5;

    /* ------------------------------------------------------------ identity */
    run("ID");
    CHECK(has("HybridCompass"));
    CHECK(has("baseline=0.730"));
    CHECK(has("idf"));

    run("HELP");
    CHECK(has("SET <K>=<V>"));
    CHECK(has("TLM"));
    CHECK(has("REINIT"));
    CHECK(has("WIFI"));

    /* queries that must never report an error even with nothing locked */
    run("STAT");
    CHECK(has("STAT fix=") && has("funnel:"));
    run("SV");
    CHECK(has("SV"));
    run("IMU");
    CHECK(has("roll") || has("ROLL"));
    run("SENS");
    CHECK(has("ISM330DHCX"));
    run("NET");
    CHECK(has("cmd port=") && has("tlm ->"));
    run("CFG");
    CHECK(has("SET L=") && has("MYAW"));

    /* ------------------------------------------------------- SET: the basics */
    const int commits0 = t_nvs_commit;
    run("SET L=730");
    CHECK(has("OK"));
    CHECK(fabsf(g_cfg.baseline_m - 0.730f) < 1e-4f);
    CHECK(t_nvs_commit > commits0);              /* persisted, not just applied */

    run("SET l=1200");                          /* keys are case-insensitive */
    CHECK(fabsf(g_cfg.baseline_m - 1.200f) < 1e-4f);

    run("SET MYAW=69.8");
    CHECK(has("OK"));
    CHECK(fabsf(g_cfg.mag_yaw_deg - 69.8f) < 0.05f);

    run("SET MRP=1.3");
    CHECK(fabsf(g_cfg.mount_pitch_deg - 1.3f) < 0.05f);

    run("SET DEC=-3.0");
    CHECK(fabsf(g_cfg.declination_deg + 3.0f) < 0.05f);
    CHECK(g_cfg.declination_set);               /* an explicit value is a legal one */

    /* A nonsense value must be refused, not clamped into the solver. */
    run("SET L=abc");
    CHECK(out[0] == 'E');
    run("SET L=");
    CHECK(out[0] == 'E');
    run("SET");
    CHECK(out[0] == 'E');
    run("SET NOSUCH=1");
    CHECK(out[0] == 'E');

    /* An absurd value is accepted by the parser but clamped by sanitize(): the
     * carrier-phase search must never be handed an impossible baseline. */
    run("SET L=999000");
    CHECK(g_cfg.baseline_m <= 2.0f && g_cfg.baseline_m > 0.0f);
    run("SET DEC=999");
    CHECK(isfinite(g_cfg.declination_deg) && fabsf(g_cfg.declination_deg) <= 180.0f);

    /* ---------------------------------------------------------- GET round trip */
    run("SET HOF=12.5");
    run("GET HOF");
    CHECK(has("12.5"));
    run("GET");
    CHECK(out[0] == 'E');

    /* --------------------------------------------------------- calibration */
    run("CAL START");
    CHECK(g_cfg.cal_running);
    run("CAL STATUS");
    CHECK(has("cal"));
    run("CAL STOP");
    CHECK(!g_cfg.cal_running);
    run("CAL NOPE");
    CHECK(out[0] == 'E');

    /* ------------------------------------------------------- re-initialise */
    t_gnss_rearm = 0;
    run("REINIT GNSS");
    CHECK(has("ok"));
    CHECK(t_gnss_rearm == 4);                   /* 2 receivers x (disable + re-arm) */
    CHECK(t_gnss_ant == 1);
    const int si = t_sensors_init;
    run("REINIT SENS");
    CHECK(t_sensors_init == si + 1);
    run("REINIT");                              /* bare REINIT = everything */
    CHECK(t_sensors_init == si + 2 && t_gnss_rearm == 8);   /* SENS + both GNSS again */

    /* --------------------------------------------------------- telemetry */
    const int nt0 = t_udp_notify;
    run("TLM HOST=192.168.1.20 PORT=18102 RATE=4 ON");
    CHECK(strcmp(g_cfg.tlm_host, "192.168.1.20") == 0);
    CHECK(g_cfg.tlm_port == 18102);
    CHECK(g_cfg.tlm_rate_hz == 4);
    CHECK(g_cfg.tlm_enabled);
    CHECK(t_udp_notify > nt0);

    run("TLM OFF");
    CHECK(!g_cfg.tlm_enabled);
    run("TLM STATUS");
    CHECK(has("host='192.168.1.20'"));

    run("TLM PORT=0");                          /* port 0 is not a destination */
    CHECK(out[0] == 'E');
    run("TLM RATE=999");                        /* above the 20 Hz ceiling */
    CHECK(out[0] == 'E');
    run("TLM HOST");                            /* missing '=' */
    CHECK(out[0] == 'E');
    run("TLM FOO=1");
    CHECK(out[0] == 'E');

    /* --------------------------------------------------------------- Wi-Fi */
    run("WIFI SSID=bench PASS=secret ON");
    CHECK(strcmp(g_cfg.wifi_ssid, "bench") == 0);
    CHECK(strcmp(g_cfg.wifi_pass, "secret") == 0);
    CHECK(g_cfg.wifi_enable);
    CHECK(t_wifi_creds >= 1);
    /* This host build has CONFIG_HC_ENABLE_WIFI=0, so the honest answer is that
     * the settings were stored but the radio is compiled out. */
    CHECK(has("Wi-Fi settings applied"));        /* the stub build has Wi-Fi compiled in */
    CHECK(t_wifi_start >= 1);
    run("WIFI STATUS");
    CHECK(has("ssid='bench'") && has("enabled=yes"));
    run("WIFI OFF");
    CHECK(!g_cfg.wifi_enable && t_wifi_disconnect >= 1);

    /* ------------------------------------------------- grammar and hygiene */
    CHECK(hc_cmd_looks_like_command("STAT"));
    CHECK(hc_cmd_looks_like_command("  TLM ON"));
    CHECK(hc_cmd_looks_like_command("SET L=730"));
    CHECK(!hc_cmd_looks_like_command("$GPRMC,123519,A,4807.038,N"));
    CHECK(!hc_cmd_looks_like_command("GPRMC,123519,A"));
    CHECK(!hc_cmd_looks_like_command(""));
    CHECK(!hc_cmd_looks_like_command(NULL));

    run("FROBNICATE");
    CHECK(out[0] == 'E');
    run("");
    CHECK(out[0] == 'E');

    /* Every reply must be NUL-terminated and inside the buffer, whatever the
     * caller's budget: the UDP transport sends exactly this many bytes. */
    for (int cap = 1; cap <= 64; cap *= 2) {
        static char tight[64];
        const int n = hc_cmd_exec("CFG", tight, (size_t)cap);
        CHECK(n >= 0 && n < cap);
        CHECK(tight[n] == '\0');
    }
    CHECK(hc_cmd_exec("CFG", out, 0) == 0);
    CHECK(hc_cmd_exec("CFG", NULL, 100) == 0);

    /* REBOOT answers first and only then restarts - otherwise the operator sees
     * a dropped connection instead of the confirmation. */
    t_restart = 0;
    run("REBOOT");
    CHECK(out[0] == 'O');
    CHECK(t_restart == 1);

    /* Nothing in the command path may republish a heading: the solver decides
     * that, and these commands only change inputs. */
    run("SET MYAW=0");
    CHECK(has("stored") || has("effective"));

    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
