#!/bin/bash
# Build the VQGraphies recovery GUI (nova-recovery-vq) as a static aarch64
# binary, same link line the system shell uses (VQE engine + QEAF components
# + the shared nova-ui framebuffer/touch layer).
set -e
cd "$(dirname "$0")/../.."
ROOT=$PWD
V=/root/build/vqe-osui
VQGDIR=$ROOT/tools/vqgraphies
CC=aarch64-linux-gnu-gcc-12
LIBS="-Wl,--start-group $V/lib/libnova-keyboard.a $V/lib/libnova-status.a \
 $V/lib/libnova-ui.a $V/lib/libnova-gesture.a \
 $V/lib/libnova-home-indicator.a $V/lib/libnova-clipboard.a \
 $V/lib/libnova-clip-history.a $V/lib/libnova-clip-os.a \
 $V/lib/libnova-copypaste.a \
 $V/lib/libnova-volume.a $V/lib/libnova-alert.a \
 $V/lib/libnova-media-volume.a $V/lib/libnova-scroll.a \
 $V/lib/libnova-flashlight.a -Wl,--end-group"

$CC -static -Os -s \
	-I"$VQGDIR/include" -I"$VQGDIR/engine" -I"$VQGDIR" -I"$VQGDIR/src" \
	-I"$V/include" -I"$ROOT/tools/qeaf/include" \
	-DNOVA_UI_NO_TTF \
	-DNOVA_FONT_FILE='"/usr/share/fonts/Roboto.ttf"' \
	-DNOVA_ICON_FONT_FILE='"/usr/share/fonts/MaterialIcons.ttf"' \
	-o out/native/nova-recovery-vq \
	"$ROOT/tools/recovery-vq/recovery_vq.c" \
	"$VQGDIR"/src/*.c \
	"$VQGDIR/engine/vqe.c" "$VQGDIR/engine/vqe_draw.c" \
	"$VQGDIR/engine/vqe_font.c" "$VQGDIR/engine/vqe_display.c" \
	"$VQGDIR/engine/vqe_path.c" \
	$LIBS -lm
echo "  nova-recovery-vq $(stat -c%s out/native/nova-recovery-vq) B"
