#!/bin/bash
# Stages the Wi-Fi stack into the native initramfs staging tree:
# QRTR services, WLFW/qcacld bring-up, wpa_supplicant (self-built musl) and
# the DHCP client service. Called by build_native_initramfs.sh with
# NATIVE_WIFI=1 after the Rust binaries are installed.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STAGE=${NATIVE_STAGE:-/tmp/nova-native-rootfs}
WPA_DIR=$ROOT/out/native/wifi
QRTR_BINS=(rmtfs tqftpserv pd-mapper)
BINDIR=${NATIVE_BINDIR:-$ROOT/out/native/release}

for b in wpa_supplicant; do
    [ -x "$WPA_DIR/$b" ] || {
        echo "missing $WPA_DIR/$b - run build/build_wpa.sh first" >&2
        exit 1
    }
done
for b in "${QRTR_BINS[@]}"; do
    [ -x "$ROOT/out/$b" ] || {
        echo "missing $ROOT/out/$b" >&2
        exit 1
    }
done
for b in wpa_cli nova-qrtr-ns nova-wlfwprobe; do
    [ -x "$STAGE/usr/bin/$b" ] || {
        echo "missing Rust binary in stage: $b" >&2
        exit 1
    }
done

install -m 0755 "$WPA_DIR/wpa_supplicant" "$STAGE/usr/bin/wpa_supplicant"
for b in "${QRTR_BINS[@]}"; do
    install -m 0755 "$ROOT/out/$b" "$STAGE/usr/bin/$b"
done

mkdir -p "$STAGE/etc" "$STAGE/var/run/wpa_supplicant" "$STAGE/sbin"
# The shell's Wi-Fi page invokes /sbin/wpa_cli; keep the upstream binary.
ln -sf ../usr/bin/wpa_cli "$STAGE/sbin/wpa_cli"
if [ -f "$ROOT/rootfs-overlay/etc/wpa_supplicant.conf" ]; then
    cp "$ROOT/rootfs-overlay/etc/wpa_supplicant.conf" "$STAGE/etc/wpa_supplicant.conf"
else
    printf 'ctrl_interface=/var/run/wpa_supplicant\nctrl_interface_group=0\nupdate_config=1\n' \
        > "$STAGE/etc/wpa_supplicant.conf"
fi

cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.qrtr-ns]
exec = "/usr/bin/nova-qrtr-ns"
restart = "always"

[service.rmtfs]
exec = "/usr/bin/rmtfs"
args = "-P -v"
restart = "always"

[service.tqftpserv]
exec = "/usr/bin/tqftpserv"
args = "-d"
restart = "always"

[service.pd-mapper]
exec = "/usr/bin/pd-mapper"
restart = "always"

[service.wifi]
exec = "/usr/bin/nova-wifid"
after = "serviced"
restart = "on-failure"
max_restarts = 100
EOF
echo "wifi stack staged"
