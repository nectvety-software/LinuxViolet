#!/bin/bash
# Build the VQGraphies shell for the host and render every screen to a PPM.
# Runs in WSL (uses gcc); needs no DRM and no device.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=${SHELL_HOST_BUILD:-/tmp/shell-host}
VQG=$ROOT/tools/vqgraphies
rm -rf "$B"
mkdir -p "$B" "$ROOT/out/vqg-demo"
# Every selectable font family in one directory for the host preview
# (Settings > Display > Customize resolves them through NOVA_FONT_DIR).
FONTDIR=/tmp/shell-fonts
rm -rf "$FONTDIR"
mkdir -p "$FONTDIR"
cp "$ROOT/tools/ui-kit/fonts/Roboto-wd75.ttf" "$FONTDIR/Roboto.ttf"
cp "$ROOT/tools/ui-kit/fonts/MaterialIcons-Regular.ttf" "$FONTDIR/MaterialIcons.ttf"
cp "$VQG/engine/fonts/Montserrat-Medium.ttf" "$FONTDIR/"
cp "$ROOT/tools/bootui/fonts/Ubuntu.ttf" "$FONTDIR/"
cp "$ROOT/tools/bootui/fonts/DejaVuSansMono.ttf" "$FONTDIR/"
CC="gcc -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter"
# SDL=1 builds the interactive window backend (tools/shell/host_sdl.c)
# instead of the PPM screenshot loop.
SDL_BUILD=${SDL:-0}
EXTRA_CFLAGS=""
EXTRA_LIBS=""
if [ "$SDL_BUILD" = "1" ]; then
    EXTRA_CFLAGS="-DNOVA_HOST_SDL $(sdl2-config --cflags)"
    EXTRA_LIBS="$(sdl2-config --libs)"
fi
INC="-I$VQG/include -I$VQG/engine -I$VQG -I$VQG/src -I$ROOT/tools/shell -I$ROOT/tools/shell-vq -I$ROOT/tools -I$ROOT/tools/ui-kit -I$ROOT/tools/qeaf/include"
FONT="-DNOVA_FONT_FILE=\"$ROOT/tools/ui-kit/fonts/Roboto-wd75.ttf\""
IFONT="-DNOVA_ICON_FONT_FILE=\"$ROOT/tools/ui-kit/fonts/MaterialIcons-Regular.ttf\""
WALL="-DNOVA_WALLPAPER_FILE=\"$ROOT/tools/ui-kit/wallpapers/nova.jpg\""
for s in "$VQG"/src/*.c; do
    $CC $INC -c "$s" -o "$B/vqg_$(basename "$s" .c).o"
done
for s in vqe vqe_draw vqe_font vqe_display vqe_path; do
    $CC $INC -c "$VQG/engine/$s.c" -o "$B/$s.o"
done
for s in nova-shell-vq screens_home screens_system screens_chrome screens_wifi screens_oobe screens_faceid screens_phone keypad_ui feedback_vq datetime_vq folders shell_core shell_icons; do
    src="$ROOT/tools/shell-vq/$s.c"
    [ -f "$src" ] || src="$ROOT/tools/shell/$s.c"
    $CC $INC -DNOVA_SHELL_HOST $FONT $IFONT $WALL -c "$src" -o "$B/$s.o"
done
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/vqg/engine" \
    -c "$ROOT/tools/ui-kit/nova-status.c" -o "$B/nova-status.o"
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/shell" -I"$ROOT/tools" \
    -c "$ROOT/tools/ui-kit/nova-kb.c" -o "$B/nova-kb.o"
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/shell" -I"$ROOT/tools" \
    -c "$ROOT/tools/ui-kit/nova-clipboard.c" -o "$B/nova-clipboard.o"
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/shell" -I"$ROOT/tools" \
    -c "$ROOT/tools/ui-kit/nova-scroll.c" -o "$B/nova-scroll.o"
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/shell" -I"$ROOT/tools" \
    -c "$ROOT/tools/ui-kit/nova-home-indicator.c" -o "$B/nova-home-indicator.o"
$CC -I"$ROOT/tools/ui-kit" -I"$ROOT/tools/shell" -I"$ROOT/tools" \
    -c "$ROOT/tools/ui-kit/nova-flashlight.c" -o "$B/nova-flashlight.o"
$CC $INC $EXTRA_CFLAGS -c "$ROOT/tools/shell/host_shim.c" -o "$B/host_shim.o"
if [ "$SDL_BUILD" = "1" ]; then
    $CC $INC $EXTRA_CFLAGS -c "$ROOT/tools/shell/host_sdl.c" -o "$B/host_sdl.o"
fi
gcc -O2 "$B"/*.o -lm $EXTRA_LIBS -o "$B/nova-shell"
if [ "$SDL_BUILD" = "1" ]; then
    echo "interactive host window - close it or press Esc to quit"
    NOVA_FONT_DIR="$FONTDIR" "$B/nova-shell"
    exit 0
fi
for sc in lock home apps control recents settings phone phone-dial font shield shield-pin; do
    NOVA_FONT_DIR="$FONTDIR" \
    NOVA_SHOT="$ROOT/out/vqg-demo/shell-$sc.ppm" SHELL_SCREEN=$sc \
        "$B/nova-shell"
    ls -la "$ROOT/out/vqg-demo/shell-$sc.ppm"
done
