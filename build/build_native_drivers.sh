#!/bin/bash
# Build nova-drives (Rust HAL / driver bridge from tools/drives-rs) for the
# Nova Native initramfs. Cargo + musl target only: no Alpine SDK.
set -euo pipefail
export PATH=/root/.cargo/bin:$PATH
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${NOVA_DRIVES_OUT:-$ROOT/out/native/drivers}
TARGET=aarch64-unknown-linux-musl
ARGS=(build --release --target "$TARGET" -p drv-os --bin nova-drives)
if [ "${NOVA_OFFLINE:-1}" = "1" ]; then
    ARGS+=(--offline)
fi

cd "$ROOT/tools/drives-rs"
cargo "${ARGS[@]}"
mkdir -p "$OUT"
install -m 0755 "target/$TARGET/release/nova-drives" "$OUT/nova-drives"
file "$OUT/nova-drives"
{
    echo "# nova-drives build manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "target=$TARGET"
    echo "rustc=$(rustc -V)"
    echo "cargo=$(cargo -V)"
    echo "git=$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "alpine_packages=none"
    echo "nova-drives sha256=$(sha256sum "$OUT/nova-drives" | cut -d' ' -f1) size=$(stat -c %s "$OUT/nova-drives")"
} | tee "$OUT/BUILD_MANIFEST.txt"
