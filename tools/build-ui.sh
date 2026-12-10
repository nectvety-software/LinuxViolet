#!/bin/bash
# Build NovaLinux UI: launcher + demo app (static aarch64)
set -euo pipefail
ROOT=/mnt/d/os-system/LinuxViolet
OUT=$ROOT/out/ui
CC=aarch64-linux-gnu-gcc-12
mkdir -p "$OUT"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -o "$OUT/nova-launcher" \
    "$ROOT/tools/launcher/launcher.c" "$ROOT/tools/ui-kit/nova-ui.c"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -o "$OUT/nova-demo" \
    "$ROOT/tools/launcher/apps/nova-demo.c" "$ROOT/tools/ui-kit/nova-ui.c"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -o "$OUT/nova-browser" \
    "$ROOT/tools/browser/main.c" "$ROOT/tools/browser/wml.c" "$ROOT/tools/ui-kit/nova-ui.c"
ls -la "$OUT"
