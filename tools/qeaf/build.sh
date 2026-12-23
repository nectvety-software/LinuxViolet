#!/bin/bash
# Build qeaf-run (static aarch64) on WSL with the cross toolchain used for the
# rest of NovaLinux. Output defaults to tools/qeaf/qeaf-run.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-aarch64-linux-gnu-gcc-12}
OUT=${1:-$HERE/qeaf-run}

# v12 GPU service: build the real Vulkan path when the Mesa headers exist
# (this dev machine), otherwise qeaf_host falls back to UNSUPPORTED stubs.
VK_FLAGS=""
if [ -d /root/build/mesa/mesa-26.3.2/include/vulkan ]; then
    VK_FLAGS="-DQEAF_HAVE_VULKAN=1 -I/root/build/mesa/mesa-26.3.2/include"
fi

# When built as part of the rootfs, link the resolved VQE OS UI component
# packages (statusbar/keyboard/clipboard/gesture/ui) so qeaf-run and every
# externally installed .qeapp use the exact same status bar, keyboard and
# clipboard implementation as the shell and system apps.  Standalone host
# builds without NOVA_VQE_UI_ROOT keep compiling the canonical sources.
if [ -n "${NOVA_VQE_UI_ROOT:-}" ] && [ -d "$NOVA_VQE_UI_ROOT/include" ]; then
    UI_FLAGS=(-I"$NOVA_VQE_UI_ROOT/include")
    UI_SRCS=()
    UI_LIBS=(-Wl,--start-group
        "$NOVA_VQE_UI_ROOT/lib/libnova-keyboard.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-status.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-ui.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-gesture.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-home-indicator.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-clipboard.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-volume.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-alert.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-media-volume.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-scroll.a"
        "$NOVA_VQE_UI_ROOT/lib/libnova-flashlight.a"
        -Wl,--end-group)
else
    UI_FLAGS=(-I"$HERE/../ui-kit")
    UI_SRCS=(
        "$HERE/../ui-kit/nova-ui.c"
        "$HERE/../ui-kit/nova-gesture.c"
        "$HERE/../ui-kit/nova-home-indicator.c"
        "$HERE/../ui-kit/nova-status.c"
        "$HERE/../ui-kit/nova-clipboard.c"
        "$HERE/../ui-kit/nova-kb.c"
        "$HERE/../ui-kit/nova-volume.c"
        "$HERE/../ui-kit/nova-alert.c"
        "$HERE/../ui-kit/nova-media-volume.c"
        "$HERE/../ui-kit/nova-scroll.c"
        "$HERE/../ui-kit/nova-flashlight.c")
    UI_LIBS=()
fi

$CC -static -Os -s -std=gnu11 -Wall -Wextra \
    -I"$HERE/include" "${UI_FLAGS[@]}" -I"$HERE/../vqg/engine" \
    $VK_FLAGS \
    -o "$OUT" \
    "$HERE/src/qeaf-run.c" "$HERE/src/qeaf_host.c" "$HERE/src/qen_loader.c" \
    "${UI_SRCS[@]}" "${UI_LIBS[@]}" -lm

ls -l "$OUT"
