#!/bin/bash
# Assemble the NovaLinux boot image for violet from kernel + initramfs + dtb.
set -euo pipefail
OUTDIR=/root/build/out
mkdir -p "$OUTDIR"
# Never put ttyGS0 (USB CDC-ACM gadget) on console=: without a USB host
# attached ttyGS0 TX never drains and /dev/console writes can hang PID 1
# before the launcher starts. Physical UART ttyMSM0 stays the console.
CMD="console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 androidboot.hardware=qcom androidboot.console=ttyMSM0 service_locator.enable=1 lpm_levels.sleep_disabled=1 loop.max_part=7 androidboot.fstab_suffix=emmc"
python3 /mnt/d/os-system/LinuxViolet/tools/mkbootimg.py \
    --template /root/build/violet-ota/boot.img \
    --kernel /root/build/violet-kernel/arch/arm64/boot/Image.gz \
    --ramdisk /root/build/initramfs.cpio.lzma \
    --dtb /root/build/violet-ota/dtb.img \
    --cmdline "$CMD" \
    --out "$OUTDIR/boot-novalinux.img"
python3 - "$OUTDIR/boot-novalinux.img" <<'PY'
import sys

data = open(sys.argv[1], "rb").read(0x1000)
# mkbootimg.py stores the 512-byte cmdline block contiguously at offset 64.
cmd = data[64:64 + 512].split(b"\x00", 1)[0].decode()
assert "console=ttyMSM0" in cmd, cmd
assert "console=ttyGS" not in cmd, cmd
print("cmdline OK:", cmd)
PY
ls -la "$OUTDIR"
