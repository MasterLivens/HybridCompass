#!/bin/sh
# Host-side tests for the algorithm- and configuration-critical modules
# (no ESP-IDF needed):
#   ./run_host_tests.sh            (uses gcc; set CC=/path/to/gcc for a 64-bit devkit)
# The esp_stub/ headers are deliberately tiny stand-ins so the firmware can be
# compiled natively; they are NOT used by the ESP-IDF build.
set -e
CC=${CC:-gcc}
here=$(cd "$(dirname "$0")" && pwd)
main="$here/../main"
mkdir -p "$here/build"

# ---- 0. source hygiene ------------------------------------------------------
# A raw CR or NUL byte inside a source file is never intentional: it is what a
# mis-escaped C escape in a patch script leaves behind, and the compiler then
# reports a missing terminating quote somewhere far from the cause. Files that
# use CRLF line endings consistently are fine - that is a checkout artefact.
if command -v python >/dev/null 2>&1 || command -v python3 >/dev/null 2>&1; then
    hy=python
    command -v python >/dev/null 2>&1 || hy=python3
    "$hy" "$here/src_hygiene.py" "$main" "$here" || exit 1
fi

# ---- 1. protocol layer ------------------------------------------------------
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/hd_proto_test" "$here/hd_proto_test.c" "$main/hd_proto.c"
"$here/build/hd_proto_test"
echo

# ---- 2. carrier-phase solver -----------------------------------------------
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/solver_test" "$here/solver_test.c" "$main/solver.c" "$main/hd_proto.c"
"$here/build/solver_test"
echo

# ---- 3. telemetry wire format (PROTOCOL.md §3) ------------------------------
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/hc_tlm_test" "$here/hc_tlm_test.c" "$main/hc_tlm.c"
"$here/build/hc_tlm_test"
echo

# ---- 3b. simultaneity decision (hc_timebase: the 1PPS pairing rule) ---------
# The bench proved both modules' NAV time can agree to 0.000 s while their rawx
# epoch counters sit 2.200 s apart, so this decides whether two blocks may be
# double-differenced at all. Pure code: no stubs needed.
"$CC" -std=gnu11 -Wall -Wextra -I "$main" \
-o "$here/build/hc_timebase_test" "$here/hc_timebase_test.c" "$main/hc_timebase.c"
"$here/build/hc_timebase_test"
echo

# ---- 4. command interface (PROTOCOL.md §2) ----------------------------------
# Real hc_cfg.c (so the clamps under test are the shipping ones) plus fakes for
# every module the interpreter can touch.
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/hc_cmd_test" "$here/hc_cmd_test.c" "$here/cmd_stubs.c" \
      "$main/hc_cmd.c" "$main/hc_cfg.c"
"$here/build/hc_cmd_test" 2>/dev/null | grep -v '^I (\|^W (\|^E (' || true

# The same interpreter, driven from the PC. Built here so it cannot rot, and it
# answers grammar questions in a millisecond instead of over a radio link:
#   ./host_test/build/cmd_eval "WIFI MODE=AP SSID=x ON" "GET APCH"
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/cmd_eval" "$here/cmd_eval.c" "$here/cmd_stubs.c" \
      "$main/hc_cmd.c" "$main/hc_cfg.c"
"$here/build/cmd_eval" "SET UDPR=7" "GET UDPR" "WIFI MODE=AP APSSID=bench APPASS=bench1234 ON" \
    2>/dev/null | grep -v '^I (\|^W (\|^E (' || true

# ---- 5. PC-side receiver must agree with the firmware's builder -------------
# main/hc_tlm.c (C, on the device) and udp_tool.py (the operator's console) are
# written independently; this feeds the exact bytes the C builder emitted through
# the Python splitter/checksum/renderer, so a column added on one side fails
# here rather than as garbled output on the bench. Skipped without python.
if command -v python >/dev/null 2>&1 || command -v python3 >/dev/null 2>&1; then
    py=python
    command -v python >/dev/null 2>&1 || py=python3
    "$here/build/hc_tlm_test" > "$here/build/tlm_dump.txt" 2>/dev/null
    "$py" "$here/tlm_roundtrip_test.py" "$here/build/tlm_dump.txt" || exit 1
    echo
fi

# --- the page hc_web.c serves, rendered without a browser -------------------
# hc_web.c cannot be compiled for the host (esp_http_server), so the JavaScript
# inside PAGE[] is only exercised on the bench. This extracts the exact bytes the
# device serves and renders them in node against a fixture status.json: a renamed
# JSON key, a typo in a panel id, or a row that silently disappears fails here.
# Skipped when python or node is missing.
if [ "${SKIP_WEB:-0}" != 1 ] && (command -v python >/dev/null 2>&1 || command -v python3 >/dev/null 2>&1); then
    py=python
    command -v python >/dev/null 2>&1 || py=python3
    "$py" "$here/web_page_check.py" || exit 1
    echo
fi

# --- type sweep over every firmware translation unit -------------------------
# Catches API/typo breakage without a full ESP-IDF install. The stubs are
# minimal, so this checks declarations/signatures, not behaviour.
if [ "${SKIP_SYNTAX:-0}" = 0 ]; then
    echo
    fails=0
    srcs="app_main gnss_rx hc_bsp hc_cfg hc_pps hd_proto imu_mag nav_out solver \
             hc_cmd hc_tlm hc_udp hc_web hc_wifi hc_timebase"
    for f in $srcs; do
        if ! "$CC" -std=gnu11 -Wall -Wextra -Wno-unused-function \
                  -I "$here/esp_stub" -I "$main" -fsyntax-only "$main/$f.c" 2>"$here/build/syntax_$f.log"; then
            echo "SYNTAX FAIL: $f.c"
            sed -n '1,12p' "$here/build/syntax_$f.log"
            fails=$((fails + 1))
        fi
    done
    # counted, never hard-coded: a list that grows must not quietly stay at 14
    n=$(printf '%s
' $srcs | wc -l | tr -d ' ')
    if [ "$fails" = 0 ]; then
        echo "syntax sweep over $n firmware sources: clean"
    else
        echo "syntax sweep: $fails file(s) failed"
        exit 1
    fi

    # ... and the same network sources with the radio compiled OUT. That is a
    # supported configuration, and its #else branches have their own bugs: a bad
    # ok() call sat in hc_cmd.c unnoticed until a no-Wi-Fi build ran.
    off="$here/build/stub_no_wifi"
    mkdir -p "$off"
    cp -r "$here/esp_stub/." "$off/"
    sed 's/#define CONFIG_HC_ENABLE_WIFI 1/#define CONFIG_HC_ENABLE_WIFI 0/' \
        "$here/esp_stub/sdkconfig.h" > "$off/sdkconfig.h"
    fails=0
    for f in app_main hc_cmd hc_tlm hc_udp hc_web hc_wifi; do
        if ! "$CC" -std=gnu11 -Wall -Wextra -Wno-unused-function \
                  -I "$off" -I "$main" -fsyntax-only "$main/$f.c" 2>"$here/build/no_wifi_$f.log"; then
            echo "SYNTAX FAIL (CONFIG_HC_ENABLE_WIFI=n): $f.c"
            sed -n '1,12p' "$here/build/no_wifi_$f.log"
            fails=$((fails + 1))
        fi
    done
    if [ "$fails" = 0 ]; then
        echo "same sources with CONFIG_HC_ENABLE_WIFI=n: clean"
    else
        echo "no-Wi-Fi syntax sweep: $fails file(s) failed"
        exit 1
    fi
fi
