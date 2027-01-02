#!/bin/bash
set -euo pipefail
OUT=/mnt/d/os-system/LinuxViolet/out/boot-novalinux-fm-launcher.img
CMD="console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 androidboot.hardware=qcom androidboot.console=ttyMSM0 service_locator.enable=1 lpm_levels.sleep_disabled=1 loop.max_part=7 androidboot.fstab_suffix=emmc"
python3 /mnt/d/os-system/LinuxViolet/tools/mkbootimg.py \
  --template /root/build/violet-ota/boot.img \
  --kernel /root/build/violet-kernel/arch/arm64/boot/Image.gz \
  --ramdisk /root/build/initramfs.cpio.lzma \
  --dtb /root/build/violet-ota/dtb.img \
  --cmdline "$CMD" --out "$OUT"
python3 - "$OUT" <<'PY'
import sys,struct,os
p=sys.argv[1]
with open(p,'rb') as f: h=f.read(4096)
cmd=h[64:64+512].split(b'\\0',1)[0].decode()
assert 'console=ttyMSM0' in cmd and 'ttyGS' not in cmd, cmd
print('BOOT_HEADER_OK',cmd)
print('BOOT_IMAGE_SIZE',os.path.getsize(p))
PY
sha256sum "$OUT"
