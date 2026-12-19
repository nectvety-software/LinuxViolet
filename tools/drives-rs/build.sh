#!/bin/bash
# Build nova-drives + libnova_drives.a for the requested target.
# Usage: bash build.sh [aarch64-unknown-linux-musl|x86_64-unknown-linux-gnu]
set -euo pipefail
cd "$(dirname "$0")"
TARGET=${1:-aarch64-unknown-linux-musl}
cargo build --release --target "$TARGET" -p drv-os --lib --bin nova-drives
ls -l "target/$TARGET/release/nova-drives" "target/$TARGET/release/libnova_drives.a"
