#!/bin/bash
# Host smoke test for nova-app: verify/install/list/info/remove a real .qeapp
# into a temporary root. Nothing outside the temp dir is touched.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
BIN=${1:-$NATIVE/target/x86_64-unknown-linux-gnu/debug}
APP=$BIN/nova-app
PKG=$ROOT/rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp
[ -x "$APP" ] || { echo "missing $APP"; exit 1; }
[ -f "$PKG" ] || { echo "missing $PKG"; exit 1; }

TMP=$(mktemp -d /tmp/nova-app-smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/root"

"$APP" verify "$PKG" | grep -q "^ok org.vqeaf.store"
"$APP" --root "$TMP/root" install "$PKG" | grep -q "installed org.vqeaf.store"
[ -x "$TMP/root/opt/apps/org.vqeaf.store/run.sh" ]
[ -f "$TMP/root/opt/apps/org.vqeaf.store/native/arm64/app.qen" ]
"$APP" --root "$TMP/root" list | grep -q "org.vqeaf.store"
"$APP" --root "$TMP/root" info org.vqeaf.store | grep -q "name=VQEAF Store"
"$APP" --root "$TMP/root" install "$PKG" | grep -q "updated org.vqeaf.store"
"$APP" --root "$TMP/root" remove org.vqeaf.store | grep -q "removed"
[ ! -e "$TMP/root/opt/apps/org.vqeaf.store" ]
echo "NOVA_APP_SMOKE_PASS"
