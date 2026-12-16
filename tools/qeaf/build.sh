#!/bin/bash
# Build qeaf-run (static aarch64) on WSL with the cross toolchain used for the
# rest of NovaLinux. Output defaults to tools/qeaf/qeaf-run.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-aarch64-linux-gnu-gcc-12}
OUT=${1:-$HERE/qeaf-run}

$CC -static -Os -s -std=gnu11 -Wall -Wextra \
    -I"$HERE/include" -I"$HERE/../ui-kit" -I"$HERE/../vqg/engine" \
    -o "$OUT" \
    "$HERE/src/qeaf-run.c" "$HERE/src/qeaf_host.c" "$HERE/src/qen_loader.c" \
    "$HERE/../ui-kit/nova-ui.c" "$HERE/../ui-kit/nova-status.c" \
    "$HERE/../ui-kit/nova-clipboard.c" "$HERE/../ui-kit/nova-kb.c" -lm

ls -l "$OUT"
