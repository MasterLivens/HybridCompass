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

# ---- 4. command interface (PROTOCOL.md §2) ----------------------------------
# Real hc_cfg.c (so the clamps under test are the shipping ones) plus fakes for
# every module the interpreter can touch.
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/hc_cmd_test" "$here/hc_cmd_test.c" "$here/cmd_stubs.c" \
      "$main/hc_cmd.c" "$main/hc_cfg.c"
"$here/build/hc_cmd_test" 2>/dev/null | grep -v '^I (\|^W (\|^E (' || true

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

# --- type sweep over every firmware translation unit -------------------------
# Catches API/typo breakage without a full ESP-IDF install. The stubs are
# minimal, so this checks declarations/signatures, not behaviour.
if [ "${SKIP_SYNTAX:-0}" = 0 ]; then
    echo
    fails=0
    for f in app_main gnss_rx hc_bsp hc_cfg hc_pps hd_proto imu_mag nav_out solver \
             hc_cmd hc_tlm hc_udp hc_web hc_wifi; do
        if ! "$CC" -std=gnu11 -Wall -Wextra -Wno-unused-function \
                  -I "$here/esp_stub" -I "$main" -fsyntax-only "$main/$f.c" 2>"$here/build/syntax_$f.log"; then
            echo "SYNTAX FAIL: $f.c"
            sed -n '1,12p' "$here/build/syntax_$f.log"
            fails=$((fails + 1))
        fi
    done
    n=14
    if [ "$fails" = 0 ]; then
        echo "syntax sweep over $n firmware sources: clean"
    else
        echo "syntax sweep: $fails file(s) failed"
        exit 1
    fi
fi
