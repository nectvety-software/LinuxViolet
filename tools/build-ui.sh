#!/bin/bash
# Build NovaLinux UI: launcher + demo app (static aarch64)
set -euo pipefail
ROOT=/mnt/d/os-system/LinuxViolet
OUT=$ROOT/out/ui
CC=aarch64-linux-gnu-gcc-12
mkdir -p "$OUT"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -o "$OUT/nova-launcher" \
    "$ROOT/tools/launcher/launcher.c" "$ROOT/tools/ui-kit/nova-ui.c" -lm
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -o "$OUT/nova-demo" \
    "$ROOT/tools/launcher/apps/nova-demo.c" "$ROOT/tools/ui-kit/nova-ui.c"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/browser/vendor" \
    -o "$OUT/nova-browser" \
    "$ROOT/tools/browser/main.c" "$ROOT/tools/browser/wml.c" \
    "$ROOT/tools/browser/js.c" \
    "$ROOT/tools/browser/vendor/quickjs.c" "$ROOT/tools/browser/vendor/dtoa.c" \
    "$ROOT/tools/browser/vendor/libregexp.c" "$ROOT/tools/browser/vendor/libunicode.c" \
    "$ROOT/tools/ui-kit/nova-ui.c" -lm
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/camera" \
    -o "$OUT/nova-camera" \
    "$ROOT/tools/camera/main.c" "$ROOT/tools/camera/cam.c" \
    "$ROOT/tools/ui-kit/nova-ui.c" -lm
ls -la "$OUT"
