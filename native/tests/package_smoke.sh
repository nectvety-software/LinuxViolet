#!/bin/bash
# End-to-end host test for nova-pkg: build a signed .nvpkg, install it into a
# temporary root + database, inspect, verify, remove, roll back. No real
# system path is touched.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
BIN=${1:-$NATIVE/target/x86_64-unknown-linux-gnu/debug}
PKG=$BIN/nova-pkg
[ -x "$PKG" ] || { echo "missing $PKG"; exit 1; }

TMP=$(mktemp -d /tmp/nova-pkg-smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
KEY=00112233445566778899aabbccddeeff

mkdir -p "$TMP/proj/payload/opt/apps/demo-app"
cat > "$TMP/proj/manifest.toml" <<'EOF'
[package]
name = "demo-app"
version = "1.0.0"
kind = "application"
arch = ["aarch64"]
depends = []
conflicts = []
description = "cli smoke"
EOF
printf '#!/bin/sh\necho demo\n' > "$TMP/proj/payload/opt/apps/demo-app/run"
chmod 755 "$TMP/proj/payload/opt/apps/demo-app/run"
echo "asset" > "$TMP/proj/payload/opt/apps/demo-app/asset.txt"

"$PKG" build "$TMP/proj" -o "$TMP/demo.nvpkg" --key "$KEY" --key-id test

mkdir -p "$TMP/root" "$TMP/db" "$TMP/keys"
echo "$KEY" > "$TMP/keys/test.key"
COMMON=(--root "$TMP/root" --db "$TMP/db" --keyring "$TMP/keys")

"$PKG" "${COMMON[@]}" install "$TMP/demo.nvpkg" | grep -q "Installed"
[ -x "$TMP/root/opt/apps/demo-app/run" ]
"$PKG" "${COMMON[@]}" list | grep -q "demo-app"
"$PKG" "${COMMON[@]}" info demo-app | grep -q 'version = "1.0.0"'
"$PKG" "${COMMON[@]}" verify | grep -q "verified"

# A different key must be rejected.
mkdir -p "$TMP/badkeys"
echo "00ff" > "$TMP/badkeys/test.key"
mkdir -p "$TMP/root2" "$TMP/db2"
if "$PKG" --root "$TMP/root2" --db "$TMP/db2" --keyring "$TMP/badkeys" \
    install "$TMP/demo.nvpkg" >/dev/null 2>&1; then
    echo "bad key was accepted"
    exit 1
fi

# Remove keeps a backup, rollback brings the package back.
"$PKG" "${COMMON[@]}" remove demo-app | grep -q "removed"
[ ! -e "$TMP/root/opt/apps/demo-app/run" ]
"$PKG" "${COMMON[@]}" rollback demo-app | grep -q "restored"
[ -x "$TMP/root/opt/apps/demo-app/run" ]
"$PKG" "${COMMON[@]}" verify | grep -q "verified"

echo "NOVA_PKG_SMOKE_PASS"
