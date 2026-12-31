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
#include "hc_log.h"
#include "hc_types.h"      /* hc_copy_str() */

/* from cmd_stubs.c */
extern int t_nvs_commit, t_udp_notify, t_gnss_rearm, t_gnss_ant;
extern int t_wifi_start, t_wifi_creds, t_wifi_apply, t_wifi_mode, t_wifi_mode_last;
extern int t_restart, t_sensors_init;
extern int t_hdsend_n, t_hdsend_cls, t_hdsend_id, t_hdsend_paylen;
extern uint8_t t_hdsend_pay[24];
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

/* The inverse, without has()'s complaint: for the checks that want something
 * absent (a password must never come back over the wire). */
static int hasnt(const char *needle)
{
    if (strstr(out, needle)) {
        printf("  reply contained the forbidden '%s':\n%s", needle, out);
        return 0;
    }
    return 1;
}

/* from cmd_stubs.c: did the command layer arm/close the Web server? */
int web_stub_starts(void);
unsigned nmea0183_stub_baud(void);   /* what the 0183 driver was last set to */
int web_stub_stops(void);
void web_stub_reset(void);
int  web_stub_ws_hz(void);
void web_stub_ws_reset(void);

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
    /* role is what was configured, running is what the radio really is: the stub
     * build boots in AP role but has not been told to start it yet. */
    CHECK(has("STAT net role=") && has("running=OFF"));
    run("SV");
    CHECK(has("SV"));
    run("IMU");
    CHECK(has("roll") || has("ROLL"));
    /* Codex review 2026-12-05: missing printf argument corrupted telemetry. */
    CHECK(has("raw compass 283.76 deg") && has("die temp 31.4 C"));
    run("SENS");
    CHECK(has("ISM330DHCX"));
    run("NET");
    CHECK(has("cmd port=") && has("tlm ->"));
    run("CFG");
    CHECK(has("SET L=") && has("MYAW"));
    CHECK(has("CFG net role=") && has("AP ssid='HybridCompass'"));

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

    /* ---------------- the time base that decides whether a GNSS angle exists */
    run("STAT");
    CHECK(has("STAT time pair=ok key=1PPS dt_1pps=+0.007 ms edge_diff=0"));
    CHECK(has("epoch-base a1 follows its 1PPS (400 ok / 0 bad, resid +0.4 ms,"));
    CHECK(has("a2 follows its 1PPS (398 ok / 1 bad, resid -0.3 ms,"));

    /* ------------------------------- the NMEA0183 line rate is a live setting */
    run("SET BAUD0183=115200");
    CHECK(out[0] == 'O');                                   /* OK */
    CHECK(nmea0183_stub_baud() == 115200u);                 /* reached the driver */
    /* and the stored value must survive as 115200: stored in a uint16_t it came
     * back as 49664 after the next boot (115200 - 65536). */
    CHECK(g_cfg.nmea0183_baud == 115200u);
    CHECK(has("applied on the fly"));                       /* and says so */
    run("SET BAUD0183=4800");
    CHECK(nmea0183_stub_baud() == 4800u);                   /* back to marine default */
    run("SET BAUD0183=600");                                /* below the 1200 floor */
    CHECK(out[0] == 'E');
    CHECK(nmea0183_stub_baud() == 4800u);                   /* rejected: unchanged */
    run("GET BAUD0183");
    CHECK(has("BAUD0183=4800"));

    /* --------------------------------------------------------------- Wi-Fi */
    /* The whole point of the role switch: no recompile to go between joining an
     * AP and being one. */
    run("WIFI MODE=STA SSID=bench PASS=secret");
    CHECK(strcmp(g_cfg.wifi_ssid, "bench") == 0);
    CHECK(strcmp(g_cfg.wifi_pass, "secret") == 0);
    CHECK(g_cfg.wifi_mode == HC_WIFI_STA);
    CHECK(t_wifi_mode_last == HC_WIFI_STA);
    CHECK(has("role set to STA"));
    CHECK(has("running=STA"));                  /* asked for == actually running */

    /* Written the way people actually write it, with the trailing ON: ON must not
     * pull the role back to whatever was running a moment ago. On the bench this
     * silently left the box in STA while answering 'OK'. */
    run("WIFI MODE=AP APSSID=benchap APPASS=bringup123 APCH=11 ON");
    CHECK(g_cfg.wifi_mode == HC_WIFI_AP);
    CHECK(t_wifi_mode_last == HC_WIFI_AP);
    CHECK(strcmp(g_cfg.ap_ssid, "benchap") == 0);
    CHECK(strcmp(g_cfg.ap_pass, "bringup123") == 0);
    CHECK(g_cfg.ap_channel == 11);
    CHECK(has("role set to AP"));
    CHECK(has("192.168.4.1"));                  /* the AP address, and how to reach it */

    /* Bare ON keeps the stored role; it does not flip anything. */
    run("WIFI ON");
    CHECK(g_cfg.wifi_mode == HC_WIFI_AP);
    CHECK(has("role set to AP"));

    run("IP");
    CHECK(has("role=AP") && has("ip=192.168.4.1") && has("ap_clients=1"));
    /* In hotspot role the PC has an address out of our DHCP pool and no other way
     * to find it, so the reply has to name the stations that joined. */
    CHECK(has("station 1: 192.168.4.2"));

    /* With AP role and no explicit destination the push follows the station that
     * joined - that is what makes the bench setup one command. */
    g_cfg.tlm_host[0] = '\0';
    run("NET");
    CHECK(has("192.168.4.2(auto)"));

    /* WPA2 needs 8 characters; a short one would silently become an open AP. */
    run("WIFI MODE=AP APPASS=short");
    CHECK(out[0] == 'E');
    run("SET APPASS=short");
    CHECK(out[0] == 'E');
    run("WIFI MODE=SPECTRE");
    CHECK(out[0] == 'E');
    run("WIFI BOGUS=1");
    CHECK(out[0] == 'E');

    run("WIFI ON");                             /* bare ON keeps the chosen role */
    CHECK(g_cfg.wifi_mode == HC_WIFI_AP);
    run("WIFI RECONNECT");
    CHECK(out[0] == 'O' && t_wifi_apply >= 1);
    /* OFF without SAVE is a request for THIS boot only. A device that has been
     * configured must never lose its network because somebody silenced the radio
     * (brown-out guard, RF-clean carrier-phase run) - the role stays in NVS and a
     * reboot brings it back. 'WIFI OFF SAVE' is the explicit, persisting form. */
    run("WIFI OFF");
    CHECK(t_wifi_mode_last == HC_WIFI_OFF);          /* the driver is silenced   */
    CHECK(g_cfg.wifi_silenced);                      /* live flag, never stored  */
    CHECK(g_cfg.wifi_mode == HC_WIFI_AP);            /* NVS role untouched       */
    CHECK(hc_cfg_wifi_role() == HC_WIFI_OFF);        /* what the boot would do   */
    CHECK(has("silenced for THIS boot"));
    CHECK(has("configured role stays AP"));
    run("WIFI STATUS");
    CHECK(has("running=OFF"));
    CHECK(has("silenced this boot"));      /* the format must carry the note */
    run("WIFI ON");
    CHECK(!g_cfg.wifi_silenced);
    CHECK(g_cfg.wifi_mode == HC_WIFI_AP);
    CHECK(t_wifi_mode_last == HC_WIFI_AP);
    run("WIFI MODE=OFF SAVE");                       /* the stick-across-reboots form */
    CHECK(g_cfg.wifi_mode == HC_WIFI_OFF);
    CHECK(!g_cfg.wifi_silenced);
    CHECK(hc_cfg_wifi_role() == HC_WIFI_OFF);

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

    /* Network parameters have to be retunable without a rebuild - that is the
     * whole point of the command layer - but a port that is already bound can
     * only be stored, and the reply must say so. */
    run("SET UDPR=10");
    CHECK(has("OK UDPR = 10"));
    run("GET UDPR");
    CHECK(has("UDPR=10"));
    run("SET UDPR=9999");
    CHECK(has("range"));
    run("SET UDPR=0");
    CHECK(has("range"));
    /* The 0183 line rate is a key too: at 4800 baud the sentence set and a STAT
     * reply queue for seconds, so retuning it without a rebuild matters. */
    run("SET BAUD0183=38400");
    /* Applied in place now (uart_setattr): the bench runs 115200 during testing and
     * a reboot in the middle of an alignment session would be silly. */
    CHECK(has("applied on the fly"));
    CHECK(!has("REBOOT"));
    CHECK(nmea0183_stub_baud() == 38400u);
    run("GET BAUD0183");
    CHECK(has("BAUD0183=38400"));
    run("SET BAUD0183=600");
    CHECK(has("range"));
    run("SET BAUD0183=abc");
    CHECK(has("number"));
    run("SET UDPH=192.168.6.139");
    CHECK(has("OK UDPH"));
    run("GET UDPH");
    CHECK(has("192.168.6.139"));
    run("SET CMDP=80");                       /* would collide with the web port */
    CHECK(has("OK CMDP = 80"));
    CHECK(g_cfg.cmd_port != g_cfg.web_port);  /* sanitize moved it off 80 */
    run("SET APCH=99");
    CHECK(has("range") || has("channel"));
    run("GET NOSUCHKEY");
    CHECK(out[0] == 'E');

    /* GET may report that a secret exists, never what it is: these replies end
     * up on a browser page and in a UDP packet. */
    hc_copy_str(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, "hunter2secret");
    hc_copy_str(g_cfg.ap_pass,   sizeof g_cfg.ap_pass,   "apsecret12");
    run("GET WPASS");
    CHECK(hasnt("hunter2") && has("set"));
    run("GET APPASS");
    CHECK(hasnt("apsecret") && has("set"));
    run("GET SSID");
    CHECK(has("SSID="));

    /* HDSEND: the raw-frame probe. The grammar is the only thing standing between a
     * typed line and a byte sequence going into the GNSS receiver, so check the byte
     * level (hex pairing, ANT selection) and both ACK branches. */
    run("HDSEND CLS=06 ID=01 PAY=0E0001 ANT=1");
    CHECK(t_hdsend_n == 1);
    CHECK(t_hdsend_cls == 0x06 && t_hdsend_id == 0x01);
    CHECK(t_hdsend_paylen == 3);
    CHECK(t_hdsend_pay[0] == 0x0E && t_hdsend_pay[1] == 0x00 && t_hdsend_pay[2] == 0x01);
    CHECK(has("ACK-OK"));
    run("HDSEND CLS=99 ID=01 ANT=2");
    CHECK(has("ACK-NAK"));
    run("HDSEND CLS=06 ID=01 ANT=1");
    CHECK(t_hdsend_paylen == 0);
    const int sent_before = t_hdsend_n;
    run("HDSEND CLS=06 ID=01 PAY=0E0");           /* odd number of hex digits */
    CHECK(out[0] == 'E');
    CHECK(t_hdsend_n == sent_before);             /* a rejected line sends nothing */
    run("HDSEND");
    CHECK(has("CLS=hh"));
    run("HDSEND LIST");
    CHECK(has("CFG-MSG") && has("NAV-SVINFO"));
    /* Regression: an optional key that is absent must not advance the scanner. On the
     * device, 'HDSEND CLS=06 ID=01 PAY=012101' (no ANT=) fed NULL to kv() and panicked
     * core 0 - the host tests missed it because every case spelled ANT=. */
    run("HDSEND CLS=06 ID=01 PAY=012101");
    CHECK(has("ACK-"));
    run("HDSEND CLS=06 ID=01");
    CHECK(has("ACK-"));
    run("HDSEND ANT=2 CLS=06 ID=01 PAY=012101");
    CHECK(t_hdsend_cls == 0x06 && t_hdsend_id == 0x01);
    /* keys in any order (it is a typed probe command): */
    run("HDSEND PAY=012101 ANT=1 CLS=06 ID=01");
    CHECK(t_hdsend_paylen == 3 && t_hdsend_pay[1] == 0x21);
    run("HDSEND CLS=06 ID=01 BOGUS=1");
    CHECK(has("unknown key"));
    /* the UART taps decide whether to consume a line with this predicate */
    CHECK(hc_cmd_looks_like_command("HDSEND CLS=06 ID=01"));
    CHECK(!hc_cmd_looks_like_command("$GPGGA,123519,4807.038,N"));

    /* Arming the radio by command must also arm the services that live behind it.
     * Boot with the role OFF (power guard, fresh board), then 'WIFI MODE=STA ON':
     * the station comes up and so must the Web UI - and OFF must close port 80.
     * Missed on the bench: link up, IP valid, page refused, NET said web=down. */
    web_stub_reset();
    g_cfg.web_enabled = true;
    run("WIFI MODE=STA SSID=bench PASS=secret123 ON");
    CHECK(g_cfg.wifi_mode == HC_WIFI_STA);
    CHECK(web_stub_starts() == 1);
    run("WIFI MODE=OFF");
    CHECK(web_stub_stops() == 1);
    /* Web ws push rate: 'WS HZ=n' works on every transport, not just the
     * page's dropdown, and 'WS' alone must report what is live now. */
    web_stub_ws_reset();
    run("WS");
    CHECK(has("push=20 Hz"));
    run("WS HZ=5");
    CHECK(web_stub_ws_hz() == 5 && g_cfg.ws_push_hz == 5 && has("stored"));
    run("WS 2");
    CHECK(web_stub_ws_hz() == 2 && has("2 Hz"));
    run("WS HZ=999");
    CHECK(web_stub_ws_hz() == 50 && g_cfg.ws_push_hz == 50);

    /* Multi-device identity: MAC-suffixed mDNS label + human NAME. The stub
     * MAC ends 9f:12, so the auto label must carry "9f12" - collision between
     * two flashed-everything devices becomes impossible by construction. */
    run("NAME");
    CHECK(has("9f12") && has("url=http://hybridcompass-9f12.local/"));
    run("NAME stern");
    CHECK(has("name='stern'") && has("9f12") && has("stored"));
    run("NAME");
    CHECK(has("NAME stern") && has("9f12"));
    run("SET HOST=stern-cabin");
    run("NAME");
    CHECK(has("http://stern-cabin.local/"));
    run("SET HOST=AUTO");
    run("NAME");
    CHECK(has("http://hybridcompass-9f12.local/"));

    /* Mag calibration over the network (USB cable is away): recorder flag,
     * offline-fit write-back with sanity clamps, and a live sample line. */
    run("CAL REC ON");
    CHECK(has("mag_record.py"));
    run("CAL STATUS");
    CHECK(has("rec=on"));
    run("CAL REC");
    run("CAL STATUS");
    CHECK(has("rec=off"));
    run("CAL LOAD OFF=1.5,-2.5,3.25 SC=1.02,0.98,1.0 FIELD=41.5");
    CHECK(has("offline calibration loaded"));
    run("CAL STATUS");
    CHECK(has("calibrated=yes") && has("1.5") && has("-2.5") && has("3.2"));
    run("CAL LOAD OFF=999,0,0 SC=1,1,1 FIELD=40");    /* |off| >= 200 */
    CHECK(has("ERR"));
    run("CAL LOAD OFF=1,2,3 SC=0.05,1,1 FIELD=40");   /* scale < 0.2  */
    CHECK(has("ERR"));
    run("CAL LOAD OFF=1,2,3 FIELD=40 MAT=1.02,0.05,0.01,0.05,0.98,0.02,0.01,0.02,1.01");
    CHECK(has("offline calibration loaded"));
    run("CAL STATUS");
    CHECK(has("MAT=") && has("full"));
    run("CAL LOAD OFF=1,2,3 FIELD=40 MAT=1,0,0,0,0,1,0,1,0");  /* det=0 */
    CHECK(has("ERR"));
    run("CAL LOAD OFF=1,2,3 FIELD=40 MAT=-1,0,0,0,1,0,0,0,1"); /* mirror */
    CHECK(has("ERR"));
    run("CAL LOAD OFF=1,2,3 SC=1,1,1 FIELD=40 MAT=1,0,0,0,1,0,0,0,1");
    CHECK(has("offline calibration loaded"));
    run("MAGSNAP");
    CHECK(has("$HCMAG,"));

    /* LOG: read the device log ring without a serial cable. */
    run("LOG");
    CHECK(has("LOG seq="));
    hc_log_capture_write("x\n", 2);   /* via the stub */
    run("LOG");
    CHECK(has("seq=1"));
    run("LOG CLEAR");
    CHECK(has("cleared"));

    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
