#!/bin/bash
# Host smoke test for nova-app: verify/install/list/info/remove a real .qeapp
# into a temporary root. Nothing outside the temp dir is touched.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
BIN=${1:-$NATIVE/target/x86_64-unknown-linux-gnu/debug}
if [ $# -eq 0 ]; then
    (cd "$NATIVE" && cargo build --offline --target x86_64-unknown-linux-gnu \
        --bin nova-app --bin qeaf-install)
fi
APP=$BIN/nova-app
INSTALL=$BIN/qeaf-install
PKG=$ROOT/rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp
[ -x "$APP" ] || { echo "missing $APP"; exit 1; }
[ -x "$INSTALL" ] || { echo "missing $INSTALL"; exit 1; }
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

mkdir -p "$TMP/native-root"
"$INSTALL" --root "$TMP/native-root" "$PKG" > "$TMP/install.log"
grep -q '^INSTALL-OK org.vqeaf.store$' "$TMP/install.log"
grep -q '^STAGE verify$' "$TMP/install.log"
[ -x "$TMP/native-root/opt/apps/org.vqeaf.store/run.sh" ]
grep -q '^publisher_signed=0$' "$TMP/native-root/opt/apps/org.vqeaf.store/.qeaf-install"
if "$INSTALL" --root "$TMP/native-root" "$TMP/missing.qeapp" > "$TMP/missing.log"; then
    echo "missing package unexpectedly installed" >&2
    exit 1
fi
grep -q '^ERROR PACKAGE_NOT_FOUND ' "$TMP/missing.log"
echo "NOVA_APP_SMOKE_PASS"
