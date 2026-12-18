#!/bin/bash
# Build qeaf-verify (static aarch64) for the device installer.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-aarch64-linux-gnu-gcc-12}
OUT=${1:-$HERE/qeaf-verify}
$CC -static -O2 -s -std=gnu11 -Wall -Wextra \
    -I"$HERE/src" -o "$OUT" \
    "$HERE/src/qeaf-verify.c" "$HERE/src/qeaf_crypto.c"
ls -l "$OUT"
