#!/bin/bash
# Build Nova Browser Core for LinuxViolet (ARM64).
# Usage: ./build.sh [--host]
set -euo pipefail
cd "$(dirname "$0")"
TARGET=aarch64-unknown-linux-gnu
if [ "${1:-}" = "--host" ]; then
    cargo build --release
    echo "host binary: target/release/nova-browser"
    exit 0
fi
# Static glibc so the binary runs on the Alpine/musl rootfs of LinuxViolet.
RUSTFLAGS="${RUSTFLAGS:-} -C target-feature=+crt-static" \
    cargo build --release --target "$TARGET"
echo "built: target/$TARGET/release/nova-browser"
ls -l "target/$TARGET/release/nova-browser"
