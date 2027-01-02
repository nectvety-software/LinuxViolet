#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
CC=${CROSS_COMPILE:-aarch64-linux-gnu-}gcc
OUT="$ROOT/out/nova-fm-daemon"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -static \
  -o "$OUT" "$ROOT/tools/fm/nova-fm-daemon.c"
file "$OUT"
sha256sum "$OUT"
