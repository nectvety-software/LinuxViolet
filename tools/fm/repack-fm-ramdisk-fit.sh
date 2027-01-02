#!/bin/bash
set -euo pipefail
RF=/root/build/rootfs
DEFER=/root/build/fm-deferred
OUT=/root/build/initramfs.cpio.lzma
mkdir -p "$DEFER"
if [ -f "$RF/usr/bin/nova-browser" ]; then
  mv "$RF/usr/bin/nova-browser" "$DEFER/nova-browser"
fi
cd "$RF"
find . -print0 | cpio --null -o -H newc 2>/dev/null | xz --format=lzma -9 -c > "$OUT"
xz --format=lzma -t "$OUT"
stat -c 'RAMDISK_SIZE=%s' "$OUT"
sha256sum "$OUT"
