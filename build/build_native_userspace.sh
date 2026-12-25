#!/bin/bash
# Build the Nova Native userspace (Rust) for LinuxViolet without any Alpine
# SDK, apk-tools or Alpine repository. Host tests run on x86_64 first; the
# ARM64 binaries are cross-compiled for aarch64-unknown-linux-musl.
#
# The legacy build scripts (build/make_rootfs.sh, build/make_recovery.sh)
# are untouched: this script writes only under out/native/.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NATIVE=$ROOT/native
OUT=${NATIVE_OUT:-$ROOT/out/native}
TARGET=${NATIVE_TARGET:-aarch64-unknown-linux-musl}
PROFILE=${NATIVE_PROFILE:-release}
BINS=(nova-init nova-serviced nova-service-cli nova-console nova-ui nova-netd nova-wifid nova-hwd nova-aplay nova-bt nova-sh-utils wifi-join nova-klog nova-watchdog nova-app qeaf-install nova-pkg nova-recovery usb-mode nova-sdcard nova-mtp nova-btattach bluetoothctl audio-route nova-audio-route nova-audiod nova-qrtr-ns nova-wlfwprobe wpa_cli aplay arecord volume-set nova-telephony nova-cam nova-camraw novacam nova-jackd novagallery)

need() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "build_native_userspace: missing $1 (Ubuntu/WSL: apt install $2)" >&2
        exit 1
    }
}
need cargo rustc
need sha256sum

if [ "${NATIVE_HOST_TESTS:-1}" = "1" ]; then
    echo "== host tests (x86_64) =="
    # .cargo/config.toml defaults to the ARM64 target; tests must run on the
    # host architecture.
    ( cd "$NATIVE" && cargo test --workspace --target x86_64-unknown-linux-gnu )
fi

echo "== cross build $TARGET ($PROFILE) =="
cd "$NATIVE"
ARGS=(build --target "$TARGET")
if [ "$PROFILE" = "release" ]; then
    ARGS+=(--release)
fi
if [ -f Cargo.lock ]; then
    ARGS+=(--locked)
fi
cargo "${ARGS[@]}"

# novacam encodes JPEG photos and MP4 video with the FFmpeg 9 runtime already
# shipped in the image (dlopen from /usr/lib/ffmpeg). Static musl cannot
# dlopen, so this single binary is relinked against the dynamic musl loader
# that the initramfs stages (same pattern as nova-video in make_rootfs.sh).
MUSL_LINKER=${MUSL_LINKER:-/root/zigcc-aarch64.sh}
if [ -x "$MUSL_LINKER" ]; then
    echo "== dynamic musl link: novacam (FFmpeg dlopen) =="
    (
        cd "$NATIVE"
        ARGS=(build --target "$TARGET" -p nova-ui --bin novacam)
        if [ "$PROFILE" = "release" ]; then
            ARGS+=(--release)
        fi
        if [ -f Cargo.lock ]; then
            ARGS+=(--locked)
        fi
        CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER="$MUSL_LINKER" \
        RUSTFLAGS="-C target-feature=-crt-static -C link-self-contained=no" \
        cargo "${ARGS[@]}"
    )
else
    echo "warning: $MUSL_LINKER missing; novacam stays static (no JPEG/MP4 export)" >&2
fi

SRC="$NATIVE/target/$TARGET/$PROFILE"
DEST="$OUT/$PROFILE"
rm -rf "$DEST"
mkdir -p "$DEST"
for b in "${BINS[@]}"; do
    [ -x "$SRC/$b" ] || { echo "missing binary: $SRC/$b" >&2; exit 1; }
    install -m 0755 "$SRC/$b" "$DEST/$b"
done


# nova-netprobe is a C daemon (AF_PACKET capture + nl80211 + raw HCI) for the
# NetProbe QEAPP; it is not part of the cargo workspace.
ZIG=${ZIG:-/root/zig/zig}
if [ -x "$ZIG" ]; then
    "$ZIG" cc -target aarch64-linux-musl -O2         -o "$DEST/nova-netprobe" "$ROOT/tools/netprobe/nova-netprobe.c"
else
    echo "warning: $ZIG missing; nova-netprobe not built" >&2
fi

{
    echo "# Nova Native userspace build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "target=$TARGET"
    echo "profile=$PROFILE"
    echo "rustc=$(rustc -V)"
    echo "cargo=$(cargo -V)"
    echo "git=$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "branch=$(git -C "$ROOT" rev-parse --abbrev-ref HEAD 2>/dev/null || echo unknown)"
    echo "alpine_packages=none"
    echo "binaries:"
    for b in "${BINS[@]}"; do
        echo "  $b sha256=$(sha256sum "$DEST/$b" | cut -d' ' -f1) size=$(stat -c %s "$DEST/$b")"
    done
} > "$OUT/BUILD_MANIFEST.txt"
cat "$OUT/BUILD_MANIFEST.txt"
