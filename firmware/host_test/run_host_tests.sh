#!/bin/sh
# Host-side unit tests for the two algorithm-critical modules (no ESP-IDF needed).
#   ./run_host_tests.sh            (uses gcc; set CC=/path/to/gcc for a 64-bit devkit)
# The esp_stub/ headers are deliberately tiny stand-ins so that hd_proto.c and
# solver.c can be compiled natively; they are NOT used by the firmware build.
set -e
CC=${CC:-gcc}
here=$(cd "$(dirname "$0")" && pwd)
main="$here/../main"
mkdir -p "$here/build"
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/hd_proto_test" "$here/hd_proto_test.c" "$main/hd_proto.c"
"$CC" -std=gnu11 -Wall -Wextra -I "$here/esp_stub" -I "$main" \
      -o "$here/build/solver_test" "$here/solver_test.c" "$main/solver.c" "$main/hd_proto.c"
"$here/build/hd_proto_test"
echo
"$here/build/solver_test"

# --- type sweep over every firmware translation unit -------------------------
# Catches API/typo breakage without a full ESP-IDF install. The stubs are
# minimal, so this checks declarations/signatures, not behaviour.
if [ "${SKIP_SYNTAX:-0}" = 0 ]; then
    echo
    fails=0
    for f in app_main gnss_rx hc_bsp hc_cfg hc_pps hd_proto imu_mag nav_out solver; do
        if ! "$CC" -std=gnu11 -Wall -Wextra -Wno-unused-function \
                  -I "$here/esp_stub" -I "$main" -fsyntax-only "$main/$f.c" 2>"$here/build/syntax_$f.log"; then
            echo "SYNTAX FAIL: $f.c"
            sed -n '1,12p' "$here/build/syntax_$f.log"
            fails=$((fails + 1))
        fi
    done
    if [ "$fails" = 0 ]; then
        echo "syntax sweep over 9 firmware sources: clean"
    else
        echo "syntax sweep: $fails file(s) failed"
        exit 1
    fi
fi
