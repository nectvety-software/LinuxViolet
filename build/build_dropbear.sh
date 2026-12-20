#!/bin/bash
# Build Dropbear (MIT) as a static aarch64 musl SSH server for the Nova Native
# initramfs. Upstream source, self-managed build with zig's musl - NOT an
# Alpine package and no apk involved.
#
# Source is cached outside the repo (like the Gecko rootfs); the pinned
# version and sha256 are the source of truth.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=DROPBEAR_2026.95
SHA256=cf7de5b2e250a95046db6b2881a4220db7ca574bce2a9f8224dbcea79bec304b
URL="https://github.com/mkj/dropbear/archive/refs/tags/$VER.tar.gz"
SRC=${DROPBEAR_SRC:-/root/build/dropbear}
OUT=${DROPBEAR_OUT:-$ROOT/out/native/ssh}
ZIG=${ZIG:-/root/zig/zig}

[ -x "$ZIG" ] || { echo "build_dropbear: missing zig at $ZIG" >&2; exit 1; }
command -v curl >/dev/null || { echo "build_dropbear: curl required" >&2; exit 1; }
mkdir -p "$SRC" "$OUT"
cd "$SRC"
if [ ! -f "dropbear-$VER.tar.gz" ]; then
    echo "fetching dropbear $VER"
    curl -sfL -o "dropbear-$VER.tar.gz" "$URL"
fi
echo "$SHA256  dropbear-$VER.tar.gz" | sha256sum -c -
[ -d "dropbear-$VER" ] || tar xzf "dropbear-$VER.tar.gz"
cd "dropbear-$VER"

if [ ! -x dropbear ] || [ "${DROPBEAR_REBUILD:-0}" = "1" ]; then
    export CC="$ZIG cc -target aarch64-linux-musl"
    export AR="$ZIG ar"
    ./configure \
        --host=aarch64-linux-musl \
        --disable-zlib \
        --disable-lastlog \
        --disable-utmp \
        --disable-utmpx \
        --disable-wtmp \
        --disable-syslog \
        --enable-static >/dev/null
    make -j"$(nproc)" PROGRAMS="dropbear dropbearkey" >/dev/null
fi

if command -v aarch64-linux-gnu-strip >/dev/null; then
    aarch64-linux-gnu-strip -s dropbear dropbearkey 2>/dev/null || true
fi
install -m 0755 dropbear "$OUT/dropbear"
install -m 0755 dropbearkey "$OUT/dropbearkey"
file "$OUT/dropbear" "$OUT/dropbearkey"
{
    echo "# Dropbear build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "version=$VER"
    echo "source=$URL"
    echo "source_sha256=$SHA256"
    echo "cc=$ZIG cc -target aarch64-linux-musl"
    echo "alpine_packages=none"
    echo "dropbear sha256=$(sha256sum "$OUT/dropbear" | cut -d' ' -f1) size=$(stat -c %s "$OUT/dropbear")"
    echo "dropbearkey sha256=$(sha256sum "$OUT/dropbearkey" | cut -d' ' -f1) size=$(stat -c %s "$OUT/dropbearkey")"
} | tee "$OUT/BUILD_MANIFEST.txt"
