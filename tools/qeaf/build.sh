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
    "$HERE/src/qeaf-run.c" "$HERE/src/qeaf_host.c" "$HERE/src/qeaf_gpu_ipc.c" "$HERE/src/qen_loader.c" \
    "$HERE/src/pkg_container.c" "$HERE/src/pkg_caps.c" "$HERE/src/pkg_select.c" \
    "$HERE/src/qeaf_crypto.c" \
    "${UI_SRCS[@]}" "${UI_LIBS[@]}" -lm

ls -l "$OUT"

# GPU helper: a separate DYNAMIC musl process so it can dlopen Turnip while
# qeaf-run itself stays static. Only built when the Vulkan headers exist.
MUSL=${MUSL_DYN_ROOT:-/root/build/musl-dyn/root}
VK_SO=/root/build/mesa/mesa-26.3.2/build-turnip/src/freedreno/vulkan/libvulkan_freedreno.so
HELPER="$HERE/qeaf-gpu-helper"
if [ -n "$VK_FLAGS" ] && [ -f "$MUSL/usr/lib/crt1.o" ] && [ -f "$VK_SO" ]; then
    GCCINC=$(aarch64-linux-gnu-gcc-12 -print-file-name=include)
    aarch64-linux-gnu-gcc-12 -O2 -Wall -Wextra -no-pie \
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 \
        -nostdinc -isystem "$MUSL/usr/include" -isystem "$GCCINC" \
        $VK_FLAGS \
        -o "$HELPER" "$HERE/src/qeaf_gpu_helper.c" \
        -nostdlib \
        "$MUSL/usr/lib/crt1.o" "$MUSL/usr/lib/crti.o" \
        "$VK_SO" \
        -L "$MUSL/usr/lib" -lc -lgcc \
        "$MUSL/usr/lib/crtn.o" \
        -Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1 -Wl,-rpath,/usr/lib
    ls -l "$HELPER"
fi
