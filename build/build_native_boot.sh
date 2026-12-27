#!/bin/bash
# Assemble a QEAF boot image from a Rust-built ARM64 kernel Image.gz (or the
# stage-2 QEAF bootloader) + initramfs + vendor DTB.
#
# Linux kernel packaging is intentionally removed:
#   - never falls back to Image.gz / kernel-Image.gz from Linux builds;
#   - requires the QEAF build manifest (`<kernel>.qeaf-manifest`) whose sha256
#     must match the selected kernel file byte-for-byte.
#
# Nothing flashed here: this script only writes an .img file to `out/` and
# verifies header v2 + kernel + ramdisk byte-for-byte offline.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
INITRD=${NATIVE_INITRAMFS:-$ROOT/out/native/initramfs-nova-native.cpio.lzma}
OUT=${NATIVE_BOOT_OUT:-$ROOT/out/boot-qeaf.img}
KERNEL=${NATIVE_KERNEL:-$ROOT/out/kernel-qeaf/Image.gz}
MANIFEST=${QEAF_KERNEL_MANIFEST:-$KERNEL.qeaf-manifest}
TEMPLATE=${NATIVE_BOOT_TEMPLATE:-/root/build/violet-ota/boot.img}
DTB=${NATIVE_DTB:-/root/build/violet-ota/dtb.img}
CMD=${NATIVE_CMDLINE:-"console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 qeaf.kernel=1"}

for f in "$INITRD" "$KERNEL" "$MANIFEST" "$TEMPLATE" "$DTB"; do
    [ -f "$f" ] || { echo "missing input: $f" >&2; exit 1; }
done

# Reject any kernel that is not produced and hashed by a QEAF build script.
grep -qx 'qeaf_kernel=1' "$MANIFEST" || {
    echo "kernel manifest $MANIFEST does not declare qeaf_kernel=1 (Linux kernel rejected)" >&2
    exit 1
}
WANT_GZ_SHA=$(grep '^gz_sha256=' "$MANIFEST" | head -1 | cut -d= -f2)
GOT_GZ_SHA=$(sha256sum "$KERNEL" | cut -d' ' -f1)
if [ -z "$WANT_GZ_SHA" ] || [ "$WANT_GZ_SHA" != "$GOT_GZ_SHA" ]; then
    echo "kernel sha256 mismatch with QEAF manifest ($GOT_GZ_SHA != $WANT_GZ_SHA)" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUT")"
EXTRA_ADDR_ARGS=()
if [ -n "${NATIVE_KERNEL_ADDR:-}" ]; then EXTRA_ADDR_ARGS+=(--kernel-addr "$NATIVE_KERNEL_ADDR"); fi
if [ -n "${NATIVE_RAMDISK_ADDR:-}" ]; then EXTRA_ADDR_ARGS+=(--ramdisk-addr "$NATIVE_RAMDISK_ADDR"); fi
if [ -n "${NATIVE_DTB_ADDR:-}" ]; then EXTRA_ADDR_ARGS+=(--dtb-addr "$NATIVE_DTB_ADDR"); fi
python3 "$ROOT/tools/mkbootimg.py" \
    --template "$TEMPLATE" \
    --kernel "$KERNEL" \
    --ramdisk "$INITRD" \
    --dtb "$DTB" \
    --cmdline "$CMD" \
    "${EXTRA_ADDR_ARGS[@]}" \
    --out "$OUT"

# Offline verification: parse header v2 and compare kernel + ramdisk byte-for-byte.
python3 - "$OUT" "$KERNEL" "$INITRD" "$DTB" <<'PY'
import hashlib
import struct
import sys

image, kernel_path, initrd_path, dtb_path = sys.argv[1:5]
data = open(image, "rb").read()
assert data[:8] == b"ANDROID!", "not an Android boot image"
page = struct.unpack_from("<I", data, 36)[0]
header_version = struct.unpack_from("<I", data, 40)[0]
kernel_size = struct.unpack_from("<I", data, 8)[0]
ramdisk_size = struct.unpack_from("<I", data, 16)[0]
dtb_size = struct.unpack_from("<I", data, 1648)[0]
cmdline = data[64:576].split(b"\0")[0].decode()
assert header_version == 2, header_version
kernel_off = page
ramdisk_off = kernel_off + ((kernel_size + page - 1) // page) * page
dtb_off = ramdisk_off + ((ramdisk_size + page - 1) // page) * page
got_kernel = data[kernel_off:kernel_off + kernel_size]
got_ramdisk = data[ramdisk_off:ramdisk_off + ramdisk_size]
got_dtb = data[dtb_off:dtb_off + dtb_size]
assert got_kernel == open(kernel_path, "rb").read(), "embedded kernel differs from QEAF kernel"
assert got_ramdisk == open(initrd_path, "rb").read(), "embedded ramdisk differs from initramfs"
assert got_dtb == open(dtb_path, "rb").read(), "embedded DTB differs from input DTB"
print("page=%d header_v2 kernel=%d ramdisk=%d dtb=%d" %
      (page, kernel_size, ramdisk_size, dtb_size))
print("cmdline=%s" % cmdline)
print("kernel_sha256=%s" % hashlib.sha256(got_kernel).hexdigest())
print("ramdisk_sha256=%s" % hashlib.sha256(got_ramdisk).hexdigest())
print("boot_verify=OK")
PY

{
    echo "boot_image=$OUT"
    echo "kernel=$KERNEL"
    echo "sha256=$(sha256sum "$OUT" | cut -d' ' -f1)"
    echo "size=$(stat -c %s "$OUT")"
} | tee "$OUT.sha256"
