#!/bin/bash
# Build bench-frame: the host (no DRM) benchmark for the QEAF present path.
# Same sources and flags family as test-host.sh, one extra translation unit
# (../ui-kit/nova-ui.c) is textually included by bench-frame.c itself.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-gcc}
OUT=${1:-$HERE/bench-frame}

$CC -O2 -std=gnu11 -Wall -Wextra -I"$HERE/include" -I"$HERE/src" \
    -I"$HERE/../ui-kit" -I"$HERE/../vqg/engine" -o "$OUT" \
    "$HERE/bench-frame.c" \
    "$HERE/../ui-kit/nova-volume.c" "$HERE/../ui-kit/nova-gesture.c" \
    "$HERE/../ui-kit/nova-home-indicator.c" "$HERE/../ui-kit/nova-status.c" \
    "$HERE/../ui-kit/nova-clipboard.c" "$HERE/../ui-kit/nova-kb.c" \
    "$HERE/../ui-kit/nova-alert.c" "$HERE/../ui-kit/nova-media-volume.c" \
    "$HERE/../ui-kit/nova-scroll.c" "$HERE/../ui-kit/nova-flashlight.c" \
    -lm

ls -l "$OUT"
