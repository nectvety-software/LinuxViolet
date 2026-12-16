#!/bin/bash
# Build NovaLinux UI: shell + apps (static aarch64)
set -euo pipefail
ROOT=/mnt/d/os-system/LinuxViolet
OUT=$ROOT/out/ui
CC=aarch64-linux-gnu-gcc-12
mkdir -p "$OUT"
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/vqg/engine" \
    -o "$OUT/nova-demo" \
    "$ROOT/tools/launcher/apps/nova-demo.c" "$ROOT/tools/ui-kit/nova-ui.c" -lm
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/vqg/engine" \
    -I"$ROOT/tools/browser/vendor" \
    -o "$OUT/nova-browser" \
    "$ROOT/tools/browser/main.c" "$ROOT/tools/browser/wml.c" \
    "$ROOT/tools/browser/js.c" \
    "$ROOT/tools/browser/vendor/quickjs.c" "$ROOT/tools/browser/vendor/dtoa.c" \
    "$ROOT/tools/browser/vendor/libregexp.c" "$ROOT/tools/browser/vendor/libunicode.c" \
    "$ROOT/tools/ui-kit/nova-ui.c" "$ROOT/tools/ui-kit/nova-status.c" \
    "$ROOT/tools/ui-kit/nova-kb.c" "$ROOT/tools/ui-kit/nova-clipboard.c" -lm
$CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/vqg/engine" \
    -I"$ROOT/tools/camera" \
    -o "$OUT/nova-camera" \
    "$ROOT/tools/camera/main.c" "$ROOT/tools/camera/cam.c" \
    "$ROOT/tools/ui-kit/nova-ui.c" "$ROOT/tools/ui-kit/nova-status.c" -lm
# Files / Gallery / Music (same UI kit, standalone apps)
for app in files gallery music; do
    $CC -static -Os -s -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/vqg/engine" \
        -I"$ROOT/tools/camera" \
        -o "$OUT/nova-$app" \
        "$ROOT/tools/$app/main.c" \
        "$ROOT/tools/ui-kit/nova-ui.c" "$ROOT/tools/ui-kit/nova-status.c" \
        "$ROOT/tools/ui-kit/nova-kb.c" "$ROOT/tools/ui-kit/nova-clipboard.c" -lm
done
# VQE shell (vendored VQGraphies + QEAF, TTF type, no LVGL)
VQGDIR=$ROOT/tools/vqgraphies
$CC -static -Os -s -std=gnu99 \
    -I"$VQGDIR/include" -I"$VQGDIR/engine" -I"$VQGDIR" \
    -I"$ROOT/tools/shell" -I"$ROOT/tools/shell-vq" -I"$ROOT/tools/ui-kit" \
    -I"$ROOT/tools/launcher/icons" -I"$ROOT/tools" \
    -DNOVA_UI_NO_TTF \
    -DNOVA_FONT_FILE='"/usr/share/fonts/Roboto.ttf"' \
    -DNOVA_ICON_FONT_FILE='"/usr/share/fonts/MaterialIcons.ttf"' \
    -o "$OUT/nova-shell" \
    "$ROOT/tools/shell-vq/nova-shell-vq.c" \
    "$ROOT/tools/shell-vq/screens_home.c" \
    "$ROOT/tools/shell-vq/screens_system.c" \
    "$ROOT/tools/shell-vq/screens_chrome.c" \
    "$ROOT/tools/shell-vq/screens_wifi.c" \
    "$ROOT/tools/shell-vq/screens_oobe.c" \
    "$ROOT/tools/shell-vq/folders.c" \
    "$ROOT/tools/shell/shell_core.c" "$ROOT/tools/shell/shell_icons.c" \
    "$VQGDIR"/src/*.c \
    "$VQGDIR/engine/vqe.c" "$VQGDIR/engine/vqe_draw.c" \
    "$VQGDIR/engine/vqe_font.c" "$VQGDIR/engine/vqe_display.c" \
    "$VQGDIR/engine/vqe_path.c" \
    "$ROOT/tools/ui-kit/nova-ui.c" "$ROOT/tools/ui-kit/nova-gesture.c" \
    "$ROOT/tools/ui-kit/nova-kb.c" "$ROOT/tools/ui-kit/nova-clipboard.c" \
    "$ROOT/tools/ui-kit/nova-status.c" -lm
ls -la "$OUT"
