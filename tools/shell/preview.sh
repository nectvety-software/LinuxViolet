#!/bin/bash
# Build the VQE shell for the host and render every screen to a PPM.
# Runs in WSL (uses gcc); needs no DRM and no device.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=/tmp/shell-host
rm -rf "$B"
mkdir -p "$B" "$ROOT/out/vqg-demo"
CC="gcc -std=c99 -O2 -Wall -Wextra -Wno-unused-parameter"
INC="-I$ROOT/tools/vqg/include -I$ROOT/tools/vqg/engine -I$ROOT/tools/vqg -I$ROOT/tools/shell"
FONT="-DNOVA_FONT_FILE=\"$ROOT/tools/ui-kit/fonts/Roboto-wd75.ttf\""
IFONT="-DNOVA_ICON_FONT_FILE=\"$ROOT/tools/ui-kit/fonts/MaterialIcons-Regular.ttf\""
WALL="-DNOVA_WALLPAPER_FILE=\"$ROOT/tools/ui-kit/wallpapers/nova.jpg\""
for s in vqe vqe_draw vqe_font vqe_display; do
    $CC $INC -c "$ROOT/tools/vqg/engine/$s.c" -o "$B/$s.o"
done
for s in shell_core shell_screens shell_icons nova-shell; do
    $CC $INC -I"$ROOT/tools" -DNOVA_SHELL_HOST $FONT $IFONT $WALL -c "$ROOT/tools/shell/$s.c" -o "$B/$s.o"
done
$CC $INC -I"$ROOT/tools" -DNOVA_SHELL_HOST -c "$ROOT/tools/media/nova-media.c" -o "$B/nova-media.o"
$CC -I"$ROOT/tools/ui-kit" -DNOVA_STATUS_NO_DRAW \
    -c "$ROOT/tools/ui-kit/nova-status.c" -o "$B/nova-status.o"
$CC $INC -c "$ROOT/tools/shell/host_shim.c" -o "$B/host_shim.o"
gcc -O2 "$B"/*.o -lm -o "$B/nova-shell"
for sc in lock home apps control recents settings; do
    NOVA_SHOT="$ROOT/out/vqg-demo/shell-$sc.ppm" SHELL_SCREEN=$sc "$B/nova-shell"
    ls -la "$ROOT/out/vqg-demo/shell-$sc.ppm"
done
