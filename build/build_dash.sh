#!/bin/bash
# Build dash (POSIX shell, BSD-style license) statically with zig musl.
#
# Why: QEAF app launchers are `run.sh` scripts and the shell's background
# commands use /bin/sh. The Alpine image got it from BusyBox; the native
# initramfs needs a real shell that is not Alpine. dash is upstream, small and
# permissive. Source is cached outside the repo and pinned by sha256.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=0.5.12
SHA256=6a474ac46e8b0b32916c4c60df694c82058d3297d8b385b74508030ca4a8f28a
URL="https://deb.debian.org/debian/pool/main/d/dash/dash-$VER.orig.tar.gz"
SRC=${DASH_SRC:-/root/build/dash}
OUT=${DASH_OUT:-$ROOT/out/native/shell}
ZIG=${ZIG:-/root/zig/zig}

[ -x "$ZIG" ] || { echo "build_dash: missing zig at $ZIG" >&2; exit 1; }
mkdir -p "$SRC" "$OUT"
cd "$SRC"
if [ ! -f "dash-$VER.tar.gz" ]; then
    curl -sfL -o "dash-$VER.tar.gz" "$URL"
fi
echo "$SHA256  dash-$VER.tar.gz" | sha256sum -c -
[ -d "dash-$VER" ] || tar xzf "dash-$VER.tar.gz"
cd "dash-$VER"

if [ ! -x src/dash ]; then
    ./configure --host=aarch64-linux-musl --enable-static \
        CC="$ZIG cc -target aarch64-linux-musl" >/dev/null
    # Cross configure cannot run link tests, so it assumes these are missing
    # and dash then declares conflicting fallbacks. musl provides all of them.
    for m in HAVE_STRTOD HAVE_KILLPG HAVE_STRSIGNAL HAVE_ISALPHA; do
        sed -i "s|^/\* #undef $m \*/$|#define $m 1|" config.h
    done
    # zig's lld rejects -Wl,--fatal-warnings from the configure default.
    sed -i 's|^LDFLAGS = .*|LDFLAGS = -static|' Makefile src/Makefile
    make -j"$(nproc)" >/dev/null
fi

if command -v aarch64-linux-gnu-strip >/dev/null; then
    aarch64-linux-gnu-strip -s src/dash 2>/dev/null || true
fi
install -m 0755 src/dash "$OUT/dash"
file "$OUT/dash"
{
    echo "# dash build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "version=$VER"
    echo "source=$URL"
    echo "source_sha256=$SHA256"
    echo "license=BSD-style (permissive)"
    echo "cc=$ZIG cc -target aarch64-linux-musl"
    echo "alpine_packages=none"
    echo "dash sha256=$(sha256sum "$OUT/dash" | cut -d' ' -f1) size=$(stat -c %s "$OUT/dash")"
} | tee "$OUT/BUILD_MANIFEST.txt"
