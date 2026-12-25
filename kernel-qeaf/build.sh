#!/bin/bash
# Builds the kernel QEAF phase-0 image: a Linux-header-compatible ARM64
# Image.gz that the existing build_native_boot.sh can wrap into boot.img.
#
#   bash kernel-qeaf/build.sh            # build Image.gz
#   bash kernel-qeaf/build.sh --boot     # also build out/boot-qeaf0.img
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
OUT=$ROOT/out/kernel-qeaf
mkdir -p "$OUT"

cd "$HERE"
RUSTFLAGS="-C relocation-model=pic -C link-arg=-T$HERE/linker.ld -C link-arg=--build-id=none" \
    cargo build --release --target aarch64-unknown-none

ELF=target/aarch64-unknown-none/release/kernel-qeaf
aarch64-linux-gnu-objcopy -O binary "$ELF" "$OUT/kernel-qeaf.bin"

python3 - "$OUT/kernel-qeaf.bin" <<'PY'
import struct, sys
path = sys.argv[1]
data = bytearray(open(path, "rb").read())
assert data[0x38:0x3c] == b"ARM\x64", data[0x38:0x3c]
size = len(data)
# image_size lives at offset 0x10 in the Linux arm64 Image header.
struct.pack_into("<Q", data, 0x10, size)
open(path, "wb").write(data)
print("kernel-qeaf image: %d bytes, entry branch=%#x" %
      (size, struct.unpack_from("<I", data, 0)[0]))
PY

gzip -9 -c "$OUT/kernel-qeaf.bin" > "$OUT/Image.gz"
ls -l "$OUT/kernel-qeaf.bin" "$OUT/Image.gz"
sha256sum "$OUT/Image.gz"

if [ "${1:-}" = "--boot" ]; then
    INITRD=${NATIVE_INITRAMFS:-$ROOT/out/native/initramfs-gallery5.cpio.lzma}
    NATIVE_KERNEL="$OUT/Image.gz" \
    NATIVE_INITRAMFS="$INITRD" \
    NATIVE_BOOT_OUT="${NATIVE_BOOT_OUT:-$ROOT/out/boot-qeaf0.img}" \
        bash "$ROOT/build/build_native_boot.sh" | tail -3
fi
