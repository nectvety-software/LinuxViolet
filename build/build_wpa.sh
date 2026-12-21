#!/bin/bash
# Build wpa_supplicant 2.11 (BSD license) statically with zig musl.
#
# Config: nl80211 driver (qcacld exposes cfg80211/nl80211; WEXT ioctl scan is
# rejected with SIOCSIWSCAN Not supported) plus WEXT as fallback, static
# libnl 3.11 built by build_libnl.sh, internal TLS/crypto/libTomMath, no
# OpenSSL/D-Bus. Features that need an ECC backend (SAE/OWE/DPP/EAP-PWD) are
# off so the binary builds with internal crypto only.
#
# This is an upstream daemon packaged by the OS itself, not an Alpine package.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=2.11
SHA256=912ea06f74e30a8e36fbb68064d6cdff218d8d591db0fc5d75dee6c81ac7fc0a
URL="https://w1.fi/releases/wpa_supplicant-$VER.tar.gz"
SRC=${WPA_SRC:-/root/build/wpa}
OUT=${WPA_OUT:-$ROOT/out/native/wifi}
LIBNL=${LIBNL_PREFIX:-/root/build/libnl/out}
ZIG=${ZIG:-/root/zig/zig}

[ -x "$ZIG" ] || { echo "build_wpa: missing zig at $ZIG" >&2; exit 1; }
[ -f "$LIBNL/lib/libnl-3.a" ] && [ -f "$LIBNL/lib/libnl-genl-3.a" ] || {
    echo "build_wpa: missing static libnl in $LIBNL - run build/build_libnl.sh first" >&2
    exit 1
}
mkdir -p "$SRC" "$OUT"
cd "$SRC"
if [ ! -f "wpa_supplicant-$VER.tar.gz" ]; then
    curl -sfL -o "wpa_supplicant-$VER.tar.gz" "$URL"
fi
echo "$SHA256  wpa_supplicant-$VER.tar.gz" | sha256sum -c -
[ -d "wpa_supplicant-$VER" ] || tar xzf "wpa_supplicant-$VER.tar.gz"
cd "wpa_supplicant-$VER/wpa_supplicant"

if [ ! -x wpa_supplicant ] || [ "${WPA_REBUILD:-0}" = "1" ]; then
    cp defconfig .config
    sed -i 's/^#CONFIG_DRIVER_WEXT=y/CONFIG_DRIVER_WEXT=y/' .config
    sed -i 's/^#CONFIG_DRIVER_NL80211=y/CONFIG_DRIVER_NL80211=y/' .config
    sed -i 's/^#CONFIG_CTRL_IFACE_UNIX=y/CONFIG_CTRL_IFACE_UNIX=y/' .config
    for opt in CONFIG_AP CONFIG_P2P CONFIG_WPS CONFIG_HS20 CONFIG_INTERWORKING \
               CONFIG_MESH CONFIG_FST CONFIG_IBSS_RSN CONFIG_CTRL_IFACE_DBUS_NEW \
               CONFIG_CTRL_IFACE_DBUS_INTRO CONFIG_DRIVER_MACSEC_LINUX \
               CONFIG_SAE CONFIG_OWE CONFIG_DPP CONFIG_DPP2 CONFIG_FILS \
               CONFIG_PASN CONFIG_EAP_PWD CONFIG_EAP_SAKE; do
        sed -i "s/^$opt=y/#$opt is not set/" .config
    done
    cat >> .config <<'EOF'
CONFIG_TLS=internal
CONFIG_CRYPTO=internal
CONFIG_INTERNAL_LIBTOMMATH=y
EOF
    if [ "${WPA_REBUILD:-0}" = "1" ]; then
        make clean >/dev/null 2>&1 || true
    fi
    make -j"$(nproc)" \
        CC="$ZIG cc -target aarch64-linux-musl -Wno-implicit-function-declaration -Wno-incompatible-function-pointer-types" \
        LIBNL_INC="$LIBNL/include/libnl3" LDFLAGS="-L$LIBNL/lib" \
        wpa_supplicant wpa_cli >/dev/null
fi

if command -v aarch64-linux-gnu-strip >/dev/null; then
    aarch64-linux-gnu-strip -s wpa_supplicant wpa_cli 2>/dev/null || true
fi
install -m 0755 wpa_supplicant "$OUT/wpa_supplicant"
install -m 0755 wpa_cli "$OUT/wpa_cli"
file "$OUT/wpa_supplicant" "$OUT/wpa_cli"
{
    echo "# wpa_supplicant build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "version=$VER"
    echo "source=$URL"
    echo "source_sha256=$SHA256"
    echo "license=BSD"
    echo "cc=$ZIG cc -target aarch64-linux-musl"
    echo "features=nl80211,wext,internal-tls,static-libnl-3.11,no-openssl,no-libnl-shared,no-dbus"
    echo "libnl_prefix=$LIBNL"
    echo "alpine_packages=none"
    for b in wpa_supplicant wpa_cli; do
        echo "$b sha256=$(sha256sum "$OUT/$b" | cut -d' ' -f1) size=$(stat -c %s "$OUT/$b")"
    done
} | tee "$OUT/BUILD_MANIFEST.txt"
