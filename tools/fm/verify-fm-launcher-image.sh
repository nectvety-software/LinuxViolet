#!/bin/bash
set -euo pipefail
IMG=/mnt/d/os-system/LinuxViolet/out/boot-novalinux-fm-launcher.img
RAM=/root/build/initramfs.cpio.lzma
LIST=/root/build/fm-launcher-ramdisk.list
xz --format=lzma -t "$RAM"
xz --format=lzma -dc "$RAM" | cpio -it 2>/dev/null > "$LIST"
for f in usr/bin/nova-fm-daemon usr/bin/nova-fm-service usr/share/qeaf/preload/nova-fm-radio.vqg init; do
  grep -Fx "$f" "$LIST" >/dev/null || { echo "MISSING $f"; exit 1; }
  echo "PRESENT $f"
done
if grep -Fx 'usr/bin/nova-browser' "$LIST" >/dev/null; then
  echo "ERROR browser unexpectedly present"; exit 1
else
  echo "NOTE nova-browser deferred to keep boot image below size gate"
fi
sha256sum "$IMG" "$RAM"
stat -c 'BOOT_BYTES=%s' "$IMG"
