#!/bin/bash
# Build the QEAF boot chain in WSL (no Linux kernel, no flashing):
#   * qeaf-bootloader: PIC AArch64 Image.gz with ARM64 Image header + manifest
#   * qeaf-uefi: PE32+ AArch64 EFI application
#   * --pack [KERNEL_BIN] : pack kernel.bin + bootargs + MANIFEST.SHA256 into
#     an LZMA initramfs and assemble out/boot-qeaf-stage2.img offline
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
OUT="$ROOT/out/qeaf-bootloader"
mkdir -p "$OUT"

export PATH="/root/.cargo/bin:$PATH"
cd "$HERE"

RUSTFLAGS="-C relocation-model=pic -C link-arg=-T$HERE/bootloader/linker.ld -C link-arg=--build-id=none" \
    cargo build --release -p qeaf-bootloader --target aarch64-unknown-none
cargo build --release -p qeaf-uefi --target aarch64-unknown-uefi

ELF="$HERE/target/aarch64-unknown-none/release/qeaf-bootloader"
RAW="$OUT/qeaf-bootloader.bin"
aarch64-linux-gnu-objcopy -O binary "$ELF" "$RAW"

python3 - "$RAW" <<'PY'
import hashlib, struct, sys
p = sys.argv[1]
d = bytearray(open(p, "rb").read())
assert d[0x38:0x3c] == b"ARM\x64", "missing ARM64 Image magic at 0x38"
size = len(d)
struct.pack_into("<Q", d, 0x10, size)
open(p, "wb").write(d)
print("qeaf-bootloader raw=%d bytes sha256=%s" % (size, hashlib.sha256(d).hexdigest()))
PY

gzip -9 -c "$RAW" > "$OUT/Image.gz"
{
    echo "qeaf_kernel=1"
    echo "kind=stage2-bootloader"
    echo "raw_sha256=$(sha256sum "$RAW" | cut -d' ' -f1)"
    echo "gz_sha256=$(sha256sum "$OUT/Image.gz" | cut -d' ' -f1)"
    echo "raw_size=$(stat -c %s "$RAW")"
} | tee "$OUT/Image.gz.qeaf-manifest"

cp "$HERE/target/aarch64-unknown-uefi/release/qeaf-uefi.efi" "$OUT/qeaf-uefi.efi"
python3 - "$OUT/qeaf-uefi.efi" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
pe, = struct.unpack_from("<I", d, 0x3c)
machine, = struct.unpack_from("<H", d, pe + 4)
magic, = struct.unpack_from("<H", d, pe + 24)
subsys, = struct.unpack_from("<H", d, pe + 24 + 68)
assert machine == 0xaa64 and magic == 0x20b and subsys == 10, "not an AArch64 PE32+ EFI application"
print("qeaf-uefi.efi: PE32+ AArch64, EFI_APPLICATION, %d bytes" % len(d))
PY

if [ "${1:-}" = "--pack" ]; then
    KERNEL_BIN=${2:-$ROOT/out/kernel-qeaf/kernel-qeaf.bin}
    python3 "$HERE/pack_qeaf_boot.py" --kernel "$KERNEL_BIN" --out "$ROOT/out/boot-qeaf-stage2.img"
fi
