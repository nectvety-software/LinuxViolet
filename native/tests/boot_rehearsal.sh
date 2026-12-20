#!/bin/bash
# Boot rehearsal for the nova-native initramfs on the host architecture.
#
# Runs the staged /init as PID 1 of a PID+mount namespace (never reboots),
# starts nova-serviced from /etc/nova/init.toml, and stops after 1.5 s.
# This exercises the real init/config/service path without touching a device.
set -euo pipefail
export PATH=/root/.cargo/bin:$PATH
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
STAGE=${NOVA_REHEARSAL_STAGE:-/tmp/nova-native-host}

cd "$NATIVE"
cargo build --release --target x86_64-unknown-linux-gnu --offline --bins

rm -rf "$STAGE"
mkdir -p "$STAGE"/proc "$STAGE"/sys "$STAGE"/dev "$STAGE"/tmp "$STAGE"/run \
         "$STAGE"/etc/nova/services "$STAGE"/usr/bin "$STAGE"/var/log
chmod 1777 "$STAGE/tmp"
BIN=$NATIVE/target/x86_64-unknown-linux-gnu/release
for b in nova-init nova-serviced nova-service-cli nova-pkg nova-recovery; do
    install -m 0755 "$BIN/$b" "$STAGE/usr/bin/$b"
done
install -m 0755 "$BIN/nova-init" "$STAGE/init"
cat > "$STAGE/etc/nova/init.toml" <<EOF
[init]
log = "$STAGE/var/log/nova-init.log"
hostname = ""
mount = true
shutdown_timeout_ms = 800
recovery = ""

[service.serviced]
exec = "$STAGE/usr/bin/nova-serviced"
args = "--config $STAGE/etc/nova/services --socket $STAGE/run/service.sock --log $STAGE/var/log/nova-serviced.log"
restart = "always"
critical = false
EOF

unshare -m -p -f --mount-proc "$STAGE/init" \
    --allow-pid1 --test --mount --config "$STAGE/etc/nova/init.toml" \
    --exit-after 1500 || true

grep -q "pid1=true" "$STAGE/var/log/nova-init.log"
grep -q "service serviced: start" "$STAGE/var/log/nova-init.log"
grep -q "all services stopped" "$STAGE/var/log/nova-serviced.log"
if grep -q "restart #" "$STAGE/var/log/nova-init.log"; then
    echo "service restarted during shutdown" >&2
    exit 1
fi
echo "NOVA_BOOT_REHEARSAL_PASS"
