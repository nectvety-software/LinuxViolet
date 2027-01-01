#!/bin/bash
# Build the NovaLinux recovery image for violet:
# Alpine initramfs + recovery overlay + GPT helper, packed with the proven
# kernel and dtb into an Android boot header v2 image.
set -euo pipefail
DL=/root/build/dl
RF=/root/build/rootfs-recovery
OVL=/mnt/d/os-system/LinuxViolet/rootfs-overlay-recovery
INITRD=/root/build/initramfs-recovery.cpio.gz
OUTDIR=/root/build/out
BASE=https://dl-cdn.alpinelinux.org/alpine/latest-stable/main/aarch64
mkdir -p "$DL" "$OUTDIR"

cd "$DL"
# Prefer the already-cached dropbear APK so an offline/DNS hiccup does not
# fail the build. Never end a pipeline with `head -1`: under `pipefail` head
# exits after the first match, upstream grep/sort get SIGPIPE and the build
# fails spuriously; `sed -n '1p'` consumes the full stream.
APK=$(ls dropbear-*.apk 2>/dev/null | grep -vE 'convert|dbclient|doc|nftrules' \
    | sort -u | sed -n '1p' || true)
if [ -z "$APK" ]; then
    APK=$(curl -fsS --retry 3 "$BASE/" 2>/dev/null \
        | grep -oE 'dropbear-[0-9][^"<]*\.apk' \
        | grep -vE 'convert|dbclient|doc|nftrules' | sort -u \
        | sed -n '1p' || true)
fi
[ -n "$APK" ] || { echo "dropbear apk not found"; exit 1; }
PKGS=("$APK" zlib-1.4-r0.apk utmps-libs-0.1.3.4-r1.apk skalibs-libs-2.16.0.0-r0.apk busybox-extras-1.38.0-r9.apk)
for f in "${PKGS[@]}"; do
    [ -f "$f" ] || curl -sfLO "$BASE/$f"
done
echo "packages: ${PKGS[*]}"

rm -rf "$RF"
mkdir -p "$RF"
tar -xzf alpine-minirootfs-3.25.0-aarch64.tar.gz -C "$RF"
for a in "${PKGS[@]}"; do
    tar -xzf "$a" -C "$RF" 2>/dev/null || true
done
rm -f "$RF"/.PKGINFO "$RF"/.SIGN.* "$RF"/.post-install "$RF"/.pre-deinstall

cp -a "$OVL"/. "$RF"/
sed -i 's/\r$//' "$RF/init" "$RF/etc/udhcpd.conf" \
    "$RF/usr/bin/flash-image" "$RF/usr/bin/list-parts" \
    "$RF/usr/bin/flash-novalinux" "$RF/usr/bin/restore-lineage"
chmod +x "$RF/init" "$RF/usr/bin/flash-image" "$RF/usr/bin/list-parts" \
    "$RF/usr/bin/flash-novalinux" "$RF/usr/bin/restore-lineage"
HASH=$(openssl passwd -6 novalinux)
[ -n "$HASH" ] || { echo "root password hash generation failed"; exit 1; }
sed -i "s|^root:[^:]*:|root:$HASH:|" "$RF/etc/shadow"
grep -q '^root:\$6\$' "$RF/etc/shadow" || {
    echo "root password was not applied"; exit 1; }
grep '^root:' "$RF/etc/shadow"
mkdir -p "$RF/etc/dropbear" "$RF/proc" "$RF/sys" "$RF/dev" "$RF/tmp" "$RF/run"
ln -sf ../usr/lib/libz.so.1 "$RF/lib/libz.so.1"
ln -sf ../usr/lib/libutmps.so.0.1 "$RF/lib/libutmps.so.0.1"

install -m 0755 /root/build/gptnames-aarch64 "$RF/usr/bin/gptnames"

# touch UI
aarch64-linux-gnu-gcc-12 -static -Os -s -o "$RF/usr/bin/recovery-ui" \
    /mnt/d/os-system/LinuxViolet/tools/recovery-ui/recovery-ui.c

# on-device fastboot shell (touch terminal + fastboot-compatible shim)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I /mnt/d/os-system/LinuxViolet/tools/fastboot-shell \
    -o "$RF/usr/bin/fastboot-shell" \
    /mnt/d/os-system/LinuxViolet/tools/fastboot-shell/fastboot-shell.c
install -m 0755 /mnt/d/os-system/LinuxViolet/tools/fastboot-shell/fastboot \
    "$RF/usr/bin/fastboot"
sed -i 's/\r$//' "$RF/usr/bin/fastboot"

# /etc/recovery.conf: image URLs and pinned hashes for the UI
sha_of() { [ -f "$1" ] && sha256sum "$1" | cut -d' ' -f1 || true; }
NOVA_BOOT_SHA=$(sha_of "$OUTDIR/boot-novalinux.img")
LIN_BOOT_SHA=$(sha_of /mnt/d/os-system/LinuxViolet/out/boot-lineage.img)
LIN_REC_SHA=$(sha_of /mnt/d/os-system/LinuxViolet/out/recovery-lineage.img)
{
    echo "NOVA_BOOT_URL=http://192.168.42.2:8000/boot-novalinux.img"
    echo "NOVA_BOOT_SHA=$NOVA_BOOT_SHA"
    echo "LIN_BOOT_URL=http://192.168.42.2:8000/boot-lineage.img"
    echo "LIN_BOOT_SHA=$LIN_BOOT_SHA"
    echo "NOVA_REC_URL=http://192.168.42.2:8000/recovery-novalinux.img"
    echo "NOVA_REC_SHA="
    echo "LIN_REC_URL=http://192.168.42.2:8000/recovery-lineage.img"
    echo "LIN_REC_SHA=$LIN_REC_SHA"
} > "$RF/etc/recovery.conf"
cat "$RF/etc/recovery.conf"

# sanity: tools must be present and executable
for t in init usr/bin/gptnames usr/bin/recovery-ui usr/bin/fastboot-shell \
         usr/bin/fastboot usr/bin/flash-image usr/bin/list-parts; do
    [ -x "$RF/$t" ] || { echo "missing: $t"; exit 1; }
done

cd "$RF"
find . -print0 | cpio --null -o -H newc 2>/dev/null | gzip -9 > "$INITRD"
ls -la "$INITRD"

# Physical UART console only; ttyGS0 console hangs when no PC USB host is attached.
CMD="console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 androidboot.hardware=qcom androidboot.console=ttyMSM0 service_locator.enable=1 lpm_levels.sleep_disabled=1 loop.max_part=7 androidboot.fstab_suffix=emmc"
python3 /mnt/d/os-system/LinuxViolet/tools/mkbootimg.py \
    --template /root/build/violet-ota/boot.img \
    --kernel /root/build/violet-kernel/arch/arm64/boot/Image.gz \
    --ramdisk "$INITRD" \
    --dtb /root/build/violet-ota/dtb.img \
    --cmdline "$CMD" \
    --out "$OUTDIR/recovery-novalinux.img"
python3 - "$OUTDIR/recovery-novalinux.img" <<'PY'
import sys

data = open(sys.argv[1], "rb").read(0x1000)
cmd = data[64:64 + 512].split(b"\x00", 1)[0].decode()
assert "console=ttyMSM0" in cmd, cmd
assert "console=ttyGS" not in cmd, cmd
print("cmdline OK:", cmd)
PY
ls -la "$OUTDIR"
