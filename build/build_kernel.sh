#!/bin/bash
# Build the sm6150 kernel for NovaLinux (violet) with GCC 12 cross toolchain.
set -euo pipefail
K=/root/lineageos-src/kernel/xiaomi/sm6150
OUT=/root/build/violet-kernel
LOG=/root/build/kernel.log
FRAG=/mnt/d/os-system/LinuxViolet/kernel/novalinux.config
mkdir -p "$OUT" /root/build
cd "$K"

export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export HOSTCC=gcc-12
export KCFLAGS="-Wno-error -Wno-address-of-packed-member"
MAKE="make O=$OUT ARCH=arm64 CC=aarch64-linux-gnu-gcc-12 HOSTCC=gcc-12"

echo "== toolchain =="
aarch64-linux-gnu-gcc-12 --version | head -1
echo "== qc rndis option =="
grep -n "QC_RNDIS" drivers/usb/gadget/Kconfig || true

echo "== configure =="
$MAKE vendor/sdmsteppe-perf_defconfig
{ cat arch/arm64/configs/vendor/violet.config; cat "$FRAG"; } >> "$OUT/.config"
$MAKE olddefconfig
grep -E "^CONFIG_USB_CONFIGFS_(RNDIS|ACM|ECM)=|^CONFIG_U_SERIAL_CONSOLE=|^CONFIG_DEVTMPFS_MOUNT=" "$OUT/.config"

echo "== build =="
$MAKE -j8 Image.gz 2>&1 | tee "$LOG"
echo "== artifacts =="
ls -la "$OUT/arch/arm64/boot/Image.gz"
