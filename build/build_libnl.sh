#!/bin/bash
# Build libnl 3.11.0 (LGPL-2.1) statically for aarch64 musl with zig cc so
# wpa_supplicant can use its nl80211 driver without any Alpine libraries.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=3.11.0
SHA256=2a56e1edefa3e68a7c00879496736fdbf62fc94ed3232c0baba127ecfa76874d
URL="https://github.com/thom311/libnl/releases/download/libnl3_11_0/libnl-$VER.tar.gz"
SRC=${LIBNL_SRC:-/root/build/libnl}
PREFIX=${LIBNL_PREFIX:-$SRC/out}
ZIG=${ZIG:-/root/zig/zig}
REBUILD=${LIBNL_REBUILD:-0}

[ -x "$ZIG" ] || { echo "build_libnl: missing zig at $ZIG" >&2; exit 1; }
mkdir -p "$SRC"
cd "$SRC"
if [ ! -f "libnl-$VER.tar.gz" ]; then
    curl -sfL -o "libnl-$VER.tar.gz" "$URL"
fi
echo "$SHA256  libnl-$VER.tar.gz" | sha256sum -c -
if [ ! -d "libnl-$VER" ]; then
    tar xzf "libnl-$VER.tar.gz"
fi

if [ "$REBUILD" = "1" ] || [ ! -f "$PREFIX/lib/libnl-3.a" ] || [ ! -f "$PREFIX/lib/libnl-genl-3.a" ]; then
    CCWRAP="$SRC/zigcc-aarch64-musl"
    cat > "$CCWRAP" <<EOF
#!/bin/sh
exec "$ZIG" cc -target aarch64-linux-musl "\$@"
EOF
    chmod +x "$CCWRAP"
    cd "$SRC/libnl-$VER"
    if [ "$REBUILD" = "1" ]; then
        make distclean >/dev/null 2>&1 || true
    fi
    ./configure --host=aarch64-linux-musl --prefix="$PREFIX" \
        --enable-static --disable-shared --enable-cli=no \
        --disable-debug --disable-pthreads \
        CC="$CCWRAP" CFLAGS="-O2 -Wno-implicit-function-declaration" >/dev/null
    make -j"$(nproc)" >/dev/null
    make install >/dev/null
fi
ls -l "$PREFIX/lib/libnl-3.a" "$PREFIX/lib/libnl-genl-3.a"
{
    echo "# libnl build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "version=$VER"
    echo "source=$URL"
    echo "source_sha256=$SHA256"
    echo "license=LGPL-2.1"
    echo "cc=$ZIG cc -target aarch64-linux-musl"
    echo "alpine_packages=none"
    for b in libnl-3.a libnl-genl-3.a libnl-route-3.a; do
        [ -f "$PREFIX/lib/$b" ] || continue
        echo "$b sha256=$(sha256sum "$PREFIX/lib/$b" | cut -d' ' -f1) size=$(stat -c %s "$PREFIX/lib/$b")"
    done
} | tee "$PREFIX/BUILD_MANIFEST.txt"
