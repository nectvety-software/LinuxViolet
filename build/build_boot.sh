#!/bin/bash
# Assemble the NovaLinux boot image for violet from kernel + initramfs + dtb.
set -euo pipefail
OUTDIR=/root/build/out
mkdir -p "$OUTDIR"
CMD="console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 androidboot.hardware=qcom androidboot.console=ttyMSM0 service_locator.enable=1 lpm_levels.sleep_disabled=1 loop.max_part=7 androidboot.fstab_suffix=emmc console=ttyGS0"
python3 /mnt/d/os-system/LinuxViolet/tools/mkbootimg.py \
    --template /root/build/violet-ota/boot.img \
    --kernel /root/build/violet-kernel/arch/arm64/boot/Image.gz \
    --ramdisk /root/build/initramfs.cpio.lzma \
    --dtb /root/build/violet-ota/dtb.img \
    --cmdline "$CMD" \
    --out "$OUTDIR/boot-novalinux.img"
ls -la "$OUTDIR"
