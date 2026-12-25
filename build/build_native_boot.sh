#!/bin/bash
# Assemble a test boot image for the Nova Native initramfs and verify it
# offline. Uses the same proven Android boot header v2 tool as the legacy
# build; nothing here depends on Alpine.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
INITRD=${NATIVE_INITRAMFS:-$ROOT/out/native/initramfs-nova-native.cpio.lzma}
OUT=${NATIVE_BOOT_OUT:-$ROOT/out/boot-nova-native.img}
KERNEL=${NATIVE_KERNEL:-/root/build/violet-kernel/arch/arm64/boot/Image.gz}
# The kernel build tree was cleaned; keep a copy of the shipped Linux
# Image.gz in out/ so boot images can still be assembled.
if [ ! -f "$KERNEL" ] && [ -f "$ROOT/../linux/kernel-Image.gz" ]; then
    KERNEL="$ROOT/../linux/kernel-Image.gz"
fi
if [ ! -f "$KERNEL" ] && [ -f "$ROOT/linux/kernel-Image.gz" ]; then
    KERNEL="$ROOT/linux/kernel-Image.gz"
fi
if [ ! -f "$KERNEL" ] && [ -f "$ROOT/out/kernel-Image.gz" ]; then
    KERNEL="$ROOT/out/kernel-Image.gz"
fi
TEMPLATE=${NATIVE_BOOT_TEMPLATE:-/root/build/violet-ota/boot.img}
DTB=${NATIVE_DTB:-/root/build/violet-ota/dtb.img}
CMD=${NATIVE_CMDLINE:-"console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 androidboot.hardware=qcom androidboot.console=ttyMSM0 service_locator.enable=1 lpm_levels.sleep_disabled=1 loop.max_part=7 androidboot.fstab_suffix=emmc"}

for f in "$INITRD" "$KERNEL" "$TEMPLATE" "$DTB"; do
    [ -f "$f" ] || { echo "missing input: $f" >&2; exit 1; }
done

mkdir -p "$(dirname "$OUT")"
python3 "$ROOT/tools/mkbootimg.py" \
    --template "$TEMPLATE" \
    --kernel "$KERNEL" \
    --ramdisk "$INITRD" \
    --dtb "$DTB" \
    --cmdline "$CMD" \
    --out "$OUT"

# Offline verification: parse header v2 and compare the embedded ramdisk
# byte-for-byte with the initramfs we just built.
python3 - "$OUT" "$INITRD" <<'PY'
import hashlib
import struct
import sys

image, initrd = sys.argv[1], sys.argv[2]
data = open(image, "rb").read()
assert data[:8] == b"ANDROID!", "not an Android boot image"
page = struct.unpack_from("<I", data, 36)[0]
header_version = struct.unpack_from("<I", data, 40)[0]
kernel_size = struct.unpack_from("<I", data, 8)[0]
ramdisk_size = struct.unpack_from("<I", data, 16)[0]
dtb_size = struct.unpack_from("<I", data, 1648)[0]
cmdline = data[64:576].split(b"\0")[0].decode()
assert header_version == 2, header_version
assert cmdline.startswith("console=ttyMSM0"), cmdline
kernel_off = page
ramdisk_off = kernel_off + ((kernel_size + page - 1) // page) * page
rot = data[ramdisk_off:ramdisk_off + ramdisk_size]
want = open(initrd, "rb").read()
assert rot == want, "embedded ramdisk differs from the initramfs"
print("page=%d header_v2 kernel=%d ramdisk=%d dtb=%d" %
      (page, kernel_size, ramdisk_size, dtb_size))
print("cmdline=%s" % cmdline)
print("ramdisk_sha256=%s" % hashlib.sha256(rot).hexdigest())
print("boot_verify=OK")
PY

{
    echo "boot_image=$OUT"
    echo "sha256=$(sha256sum "$OUT" | cut -d' ' -f1)"
    echo "size=$(stat -c %s "$OUT")"
} | tee "$OUT.sha256"
