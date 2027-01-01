#!/bin/bash
# Build qeaf-run (static aarch64) on WSL with the cross toolchain used for the
# rest of NovaLinux. Output defaults to tools/qeaf/qeaf-run.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-aarch64-linux-gnu-gcc-12}
OUT=${1:-$HERE/qeaf-run}

# The v13 HTTP/HTTPS + gRPC service links a static aarch64 OpenSSL. The
# default directory holds the aarch64 static archives (libssl.a, libcrypto.a
# and its zlib/zstd/jitterentropy dependencies) and include/openssl, extracted
# from Ubuntu arm64 debs (see README.md, Build).
OPENSSL_DIR=${QEAF_OPENSSL_DIR:-/root/build/qeaf-aarch64-openssl}
for f in lib/libssl.a lib/libcrypto.a lib/libz.a lib/libzstd.a \
         lib/libjitterentropy.a include/openssl/ssl.h; do
    if [ ! -f "$OPENSSL_DIR/$f" ]; then
        echo "build.sh: missing $OPENSSL_DIR/$f" >&2
        echo "build.sh: set QEAF_OPENSSL_DIR to a directory prepared as described in README.md" >&2
        exit 1
    fi
done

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

$CC -static -Os -s -std=gnu11 -Wall -Wextra -pthread \
    -I"$HERE/include" "${UI_FLAGS[@]}" -I"$HERE/../vqg/engine" \
    -I"$OPENSSL_DIR/include" \
    -o "$OUT" \
    "$HERE/src/qeaf-run.c" "$HERE/src/qeaf_host.c" "$HERE/src/qen_loader.c" \
    "${UI_SRCS[@]}" "${UI_LIBS[@]}" \
    "$OPENSSL_DIR/lib/libssl.a" "$OPENSSL_DIR/lib/libcrypto.a" \
    "$OPENSSL_DIR/lib/libz.a" "$OPENSSL_DIR/lib/libzstd.a" \
    "$OPENSSL_DIR/lib/libjitterentropy.a" -pthread -lm

ls -l "$OUT"
