#!/bin/bash
# Rebuild the C front-end apps that link the shared clipboard/selection
# libraries, so every app in the image carries the same version
# (nova-clipboard v2 + request channel, nova-copypaste -> nova-selection,
# optional nova-clip-history sheet).
#
#   bash build/build_native_clip_apps.sh            # all apps
#   bash build/build_native_clip_apps.sh browser    # just one
#
# Output: out/native/<app>. Install into the rootfs with `install -m 0755`
# (build_native_initramfs.sh stages /root/build/rootfs/usr/bin/*).
set -e
cd "$(dirname "$0")/.."
ROOT=$PWD
V=/root/build/vqe-osui
ENG=$ROOT/tools/selection-rs/target/aarch64-unknown-linux-gnu/release/libnova_selection.a
CC=aarch64-linux-gnu-gcc-12
LIBS="-Wl,--start-group $V/lib/libnova-keyboard.a $V/lib/libnova-status.a \
 $V/lib/libnova-ui.a $V/lib/libnova-gesture.a \
 $V/lib/libnova-home-indicator.a $V/lib/libnova-clipboard.a \
 $V/lib/libnova-clip-history.a $V/lib/libnova-clip-os.a \
 $V/lib/libnova-copypaste.a \
 $V/lib/libnova-volume.a $V/lib/libnova-alert.a \
 $V/lib/libnova-media-volume.a $V/lib/libnova-scroll.a \
 $V/lib/libnova-flashlight.a -Wl,--end-group"
INC="-I$ROOT/tools/ui-kit -I$V/include -I$ROOT/tools/selection-rs/include"

[ -f "$ENG" ] || { echo "missing $ENG (cargo build -p nova-selection --target aarch64-unknown-linux-gnu)" >&2; exit 1; }
# umbrella glue archive (model + ui) so apps call nv_clip_os_* only
$CC -O2 -c -I"$ROOT/tools/ui-kit" -o /tmp/nova-clip-os.o tools/ui-kit/nova-clip-os.c
$CC -O2 -c -I"$ROOT/tools/ui-kit" -o /tmp/nova-clip-os-ui.o tools/ui-kit/nova-clip-os-ui.c
rm -f $V/lib/libnova-clip-os.a
ar rcs $V/lib/libnova-clip-os.a /tmp/nova-clip-os.o /tmp/nova-clip-os-ui.o

mkdir -p out/native

build_files() {
	$CC -static -Os -s -DNOVA_SEL_STATIC $INC -I"$ROOT/tools/files" -I"$ROOT/tools/camera" \
		-o out/native/nova-files tools/files/main.c tools/ui-kit/nova-sel.c \
		"$ENG" $LIBS -lm
	echo "  nova-files $(stat -c%s out/native/nova-files) B"
}

build_ai() {
	NAI=$ROOT/tools/nova-ai
	$CC -static -Os -s -DNOVA_SEL_STATIC -pthread $INC -I"$NAI" \
		-o out/native/nova-ai \
		"$NAI/main.c" "$NAI/ai_agent.c" "$NAI/ai_intent.c" \
		"$NAI/ai_voice.c" "$NAI/ai_mcp.c" "$NAI/ai_tools.c" \
		"$NAI/ai_json.c" "$NAI/ai_http.c" "$NAI/ai_parse.c" \
		tools/ui-kit/nova-sel.c "$ENG" $LIBS -lm
	echo "  nova-ai $(stat -c%s out/native/nova-ai) B"
}

build_browser() {
	B=$ROOT/tools/browser
	$CC -static -Os -s -DNOVA_SEL_STATIC $INC -I"$B/vendor" \
		-I"$ROOT/tools/vqg/engine" \
		-o out/native/nova-browser-c \
		"$B/main.c" "$B/wml.c" "$B/js.c" \
		"$B/vendor/quickjs.c" "$B/vendor/dtoa.c" \
		"$B/vendor/libregexp.c" "$B/vendor/libunicode.c" \
		tools/ui-kit/nova-sel.c "$ENG" $LIBS -lm
	echo "  nova-browser-c $(stat -c%s out/native/nova-browser-c) B"
}

build_iot() {
	I=$ROOT/tools/iot
	$CC -static -Os -s $INC -I"$I" -I"$ROOT/tools/vqg/engine" \
		-o out/native/nova-iot \
		"$I/main.c" "$I/iot_core.c" "$I/iot_link.c" "$I/iot_ble.c" \
		"$I/iot_wifi.c" "$I/iot_bt.c" "$I/iot_usb.c" \
		$LIBS -lm
	echo "  nova-iot $(stat -c%s out/native/nova-iot) B"
}

build_shell() {
	VQGDIR=$ROOT/tools/vqgraphies
	$CC -static -Os -s \
		-I"$VQGDIR/include" -I"$VQGDIR/engine" -I"$VQGDIR" -I"$VQGDIR/src" \
		-I"$ROOT/tools/shell" -I"$ROOT/tools/shell-vq" \
		-I"$V/lib/../include" -I"$V/include" \
		-I"$ROOT/tools/launcher/icons" -I"$ROOT/tools" \
		-I"$ROOT/tools/qeaf/include" \
		-DNOVA_UI_NO_TTF \
		-DNOVA_FONT_FILE='"/usr/share/fonts/Roboto.ttf"' \
		-DNOVA_ICON_FONT_FILE='"/usr/share/fonts/MaterialIcons.ttf"' \
		-o out/native/nova-shell \
		"$ROOT"/tools/shell-vq/nova-shell-vq.c \
		"$ROOT"/tools/shell-vq/screens_home.c \
		"$ROOT"/tools/shell-vq/screens_system.c \
		"$ROOT"/tools/shell-vq/screens_chrome.c \
		"$ROOT"/tools/shell-vq/screens_wifi.c \
		"$ROOT"/tools/shell-vq/screens_oobe.c \
		"$ROOT"/tools/shell-vq/screens_faceid.c \
		"$ROOT"/tools/shell-vq/keypad_ui.c \
		"$ROOT"/tools/shell-vq/screens_phone.c \
		"$ROOT"/tools/shell-vq/feedback_vq.c \
		"$ROOT"/tools/shell-vq/datetime_vq.c \
		"$ROOT"/tools/shell-vq/folders.c \
		"$ROOT"/tools/shell/shell_core.c \
		"$ROOT"/tools/shell/shell_icons.c \
		"$VQGDIR"/src/*.c \
		"$VQGDIR/engine/vqe.c" "$VQGDIR/engine/vqe_draw.c" \
		"$VQGDIR/engine/vqe_font.c" "$VQGDIR/engine/vqe_display.c" \
		"$VQGDIR/engine/vqe_path.c" \
		$LIBS -lm
	echo "  nova-shell $(stat -c%s out/native/nova-shell) B"
}

build_clip() {
	$CC -static -Os -s -o out/native/nova-clip tools/clipctl/clipctl.c \
		$V/lib/libnova-clipboard.a
	echo "  nova-clip $(stat -c%s out/native/nova-clip) B"
}

targets=${*:-files ai browser iot shell clip}
for t in $targets; do
	echo "== $t"
	case $t in
	files) build_files ;;
	ai) build_ai ;;
	browser) build_browser ;;
	iot) build_iot ;;
	shell) build_shell ;;
	clip) build_clip ;;
	*) echo "unknown target $t" >&2; exit 2 ;;
	esac
done
