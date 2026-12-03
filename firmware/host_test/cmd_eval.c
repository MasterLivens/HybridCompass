/**
 * cmd_eval — run command lines through the shipping interpreter on the PC.
 *
 *   ./build/cmd_eval "WIFI MODE=AP APSSID=bench APPASS=bench1234 ON" "GET APCH" ...
 *   echo "STAT" | ./build/cmd_eval
 *
 * Same grammar, same clamps, same NVS-shaped struct as the device (hc_cfg.c is
 * linked for real; the rest is stubbed), so a grammar mistake shows up here in a
 * millisecond instead of over a flaky radio link.
 */
#include <stdio.h>
#include <string.h>

#include "hc_cfg.h"
#include "hc_cmd.h"

int main(int argc, char **argv)
{
    /* Start from something a bench user would recognise, so SET/GET round trips
     * look the same as they do on a board that has been configured. */
    g_cfg.baseline_m  = 0.730f;
    g_cfg.web_port    = 80;
    g_cfg.cmd_port    = 18101;
    g_cfg.tlm_port    = 18100;
    g_cfg.tlm_rate_hz = 5;

    static char line[256];
    for (int i = 1; i < argc; i++) {
        if (i > 1) {
            printf("\n");
        }
        printf("$ %s\n", argv[i]);
        char reply[HC_CMD_REPLY_MAX];
        const int n = hc_cmd_exec(argv[i], reply, sizeof reply);
        fwrite(reply, 1, (size_t)(n > 0 ? n : 0), stdout);
    }
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) {
            continue;
        }
        printf("\n$ %s\n", line);
        static char reply[HC_CMD_REPLY_MAX];
        const int n = hc_cmd_exec(line, reply, sizeof reply);
        fwrite(reply, 1, (size_t)(n > 0 ? n : 0), stdout);
    }
    return 0;
}
