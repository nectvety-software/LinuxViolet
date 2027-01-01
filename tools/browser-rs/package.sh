#!/bin/bash
# Stage the binary for the rootfs (called from build/make_rootfs.sh) and
# print the checksums the release notes record.
set -euo pipefail
cd "$(dirname "$0")"
ROOTFS="${1:-/root/build/rootfs}"
TARGET=aarch64-unknown-linux-gnu
BIN="target/$TARGET/release/nova-browser"
[ -x "$BIN" ] || { echo "run ./build.sh first"; exit 1; }
install -m 0755 "$BIN" "$ROOTFS/usr/bin/nova-browser"
echo "installed $ROOTFS/usr/bin/nova-browser"
sha256sum "$ROOTFS/usr/bin/nova-browser"
