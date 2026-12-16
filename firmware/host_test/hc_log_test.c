/* host test: hc_log ring mirror (Web /log and 'LOG' live on this). */
#include <stdio.h>
#include <string.h>
#include "hc_log.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    CHECK(hc_log_capture_init(2) == 0);   /* 2 kB ring for the tests */

    hc_log_capture_write("alpha\n", 6);
    hc_log_capture_write("bravo\n", 6);
    hc_log_capture_write("multi\nline\n", 11);   /* one write, two lines */

    char buf[512];
    uint32_t next = 0;
    CHECK(hc_log_tail(0, buf, sizeof buf, &next) == 23);
    CHECK(next == 4);
    CHECK(strcmp(buf, "alpha\nbravo\nmulti\nline\n") == 0);

    /* since-advancing tail: only newer lines */
    CHECK(hc_log_tail(2, buf, sizeof buf, &next) == 11);
    CHECK(strcmp(buf, "multi\nline\n") == 0);

    /* overflow: ring keeps the newest, counts the drop */
    for (int i = 0; i < 200; i++) {
        hc_log_capture_write("0123456789012345678901234567890123456789\n", 41);
    }
    CHECK(hc_log_dropped() > 0);
    size_t n = hc_log_tail(0, buf, sizeof buf, &next);
    CHECK(n > 0 && n <= 512);
    CHECK(next == 204);
    /* the newest line must be present in the tail */
    CHECK(strstr(buf, "0123456789") != NULL);

    hc_log_capture_clear();
    CHECK(hc_log_tail(0, buf, sizeof buf, &next) == 0);
    CHECK(next == 204);                   /* seq never rewinds */

    printf("hc_log_test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
