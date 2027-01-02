#!/bin/bash
# Build Alpine-based NovaLinux initramfs for violet.
set -euo pipefail
DL=/root/build/dl
RF=/root/build/rootfs
OVL=/mnt/d/os-system/LinuxViolet/rootfs-overlay
# LZMA instead of gzip: same kernel support (CONFIG_RD_LZMA), ~24 MB vs
# ~38 MB, below the bootloader's boot image/ramdisk limit on violet.
OUT=/root/build/initramfs.cpio.lzma
BASE=https://dl-cdn.alpinelinux.org/alpine/latest-stable/main/aarch64
mkdir -p "$DL"

cd "$DL"
APK=$(curl -s "$BASE/" | grep -oE 'dropbear-[0-9][^"<]*\.apk' \
    | grep -vE 'convert|dbclient|doc|nftrules' | sort -u | sed -n 1p || true)
if [ -z "$APK" ]; then
    # offline: fall back to a previously downloaded package
    APK=$(ls dropbear-*.apk 2>/dev/null | grep -vE 'convert|dbclient|doc|nftrules' \
        | sort -u | sed -n 1p || true)
fi
[ -n "$APK" ] || { echo "dropbear apk not found"; exit 1; }
PKGS=("$APK" zlib-1.4-r0.apk utmps-libs-0.1.3.4-r1.apk skalibs-libs-2.16.0.0-r0.apk busybox-extras-1.38.0-r9.apk zip-3.0-r13.apk)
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

# Bluetooth userland: BlueZ over the system D-Bus (bluetoothd, bluetoothctl,
# btmgmt). The HID input, A2DP and HFP profiles are built into bluetoothd.
BLZ=/root/build/bluez-pkgs
mkdir -p "$BLZ"
BLZPKGS=(bluez-5.88-r0.apk bluez-btmgmt-5.88-r0.apk dbus-1.16.6-r0.apk
         dbus-libs-1.16.6-r0.apk libexpat-2.11.0-r0.apk glib-2.90.2-r0.apk
         libffi-3.8.3-r0.apk libintl-1.0-r0.apk pcre2-10.49-r0.apk
         json-c-0.19-r1.apk eudev-libs-3.2.15-r0.apk readline-8.3.3-r1.apk
         libncursesw-6.6_p20261114-r0.apk
         ncurses-terminfo-base-6.6_p20261114-r0.apk)
for f in "${BLZPKGS[@]}"; do
    [ -f "$BLZ/$f" ] || curl -sfL -o "$BLZ/$f" "$BASE/$f"
done
for f in "${BLZPKGS[@]}"; do
    tar -xzf "$BLZ/$f" -C "$RF" 2>/dev/null || true
done
rm -f "$RF"/.PKGINFO "$RF"/.SIGN.* "$RF"/.pre-install "$RF"/.post-install "$RF"/.pre-deinstall

# Audio userland: ALSA (aplay/amixer), tinyalsa (tinymix/tinyplay/mixer for
# the CAF controls), mpg123 and BlueALSA (A2DP source) with codec libraries.
# BT music does not need the ADSP soundcard: BlueALSA encodes and pushes PCM
# straight to the headset.
AUD=/root/build/audio-pkgs
CBASE=https://dl-cdn.alpinelinux.org/alpine/latest-stable/community/aarch64
mkdir -p "$AUD/main" "$AUD/community"
AUDIO_MAIN=(alsa-lib-1.2.16.1-r0.apk alsa-ucm-conf-1.2.16.1-r1.apk
            alsa-utils-1.2.16-r0.apk bluez-libs-5.88-r0.apk
            dialog-1.3.20260721-r0.apk fftw-single-libs-3.3.11-r0.apk
            libblkid-2.42.4-r3.apk libbsd-0.12.2-r0.apk libeconf-0.8.8-r0.apk
            libformw-6.6_p20261114-r0.apk libgcc-15.2.0-r9.apk
            libjpeg-turbo-3.1.3-r0.apk
            libmd-1.3.0-r0.apk libmenuw-6.6_p20261114-r0.apk
            libmount-2.42.4-r3.apk libpanelw-6.6_p20261114-r0.apk
            libsharpyuv-1.6.0-r0.apk libstdc++-15.2.0-r9.apk
            libwebp-1.6.0-r0.apk
            mpg123-1.33.7-r0.apk mpg123-libs-1.33.7-r0.apk
            opus-1.6.1-r0.apk spandsp-0.0.6-r5.apk tiff-4.7.2-r0.apk
            zlib-1.4-r0.apk zstd-libs-1.6.0-r1.apk)
# espeak-ng + pcaudiolib give Nova AI offline Vietnamese TTS (voice mode);
# libgcc/libstdc++ above are its runtime dependencies.
AUDIO_COMMUNITY=(bluez-alsa-5.0.0-r0.apk bluez-alsa-utils-5.0.0-r0.apk
                 espeak-ng-1.52.0-r1.apk
                 fdk-aac-2.0.2-r4.apk libfreeaptx-0.2.2-r0.apk
                 liblc3-1.0.4-r0.apk libldac-2.0.2.3-r1.apk
                 pcaudiolib-1.3-r0.apk sbc-2.1-r0.apk
                 tinyalsa-2.0.0-r4.apk)
for f in "${AUDIO_MAIN[@]}"; do
    [ -f "$AUD/main/$f" ] || curl -sfL -o "$AUD/main/$f" "$BASE/$f"
done
for f in "${AUDIO_COMMUNITY[@]}"; do
    [ -f "$AUD/community/$f" ] || curl -sfL -o "$AUD/community/$f" "$CBASE/$f"
done
for f in "${AUDIO_MAIN[@]}"; do tar -xzf "$AUD/main/$f" -C "$RF" 2>/dev/null || true; done
for f in "${AUDIO_COMMUNITY[@]}"; do tar -xzf "$AUD/community/$f" -C "$RF" 2>/dev/null || true; done
rm -f "$RF"/.PKGINFO "$RF"/.SIGN.* "$RF"/.pre-install "$RF"/.post-install \
    "$RF"/.pre-deinstall "$RF"/.post-upgrade "$RF"/.pre-upgrade

echo "== dropbear NEEDED =="
aarch64-linux-gnu-readelf -d "$RF/usr/sbin/dropbear" | grep NEEDED || true
echo "== busybox applets =="
( set +o pipefail
  for a in getty ip ifconfig login; do
      tr '\0' '\n' < "$RF/bin/busybox" | grep -qx "$a" && echo "yes: $a" || echo "no:  $a"
  done
  tr '\0' '\n' < "$RF/bin/busybox-extras" | grep -qx udhcpd && echo "yes: extras udhcpd" || echo "no:  extras udhcpd"
)
ls -la "$RF/usr/lib/libskarnet.so.2.16" "$RF/usr/lib/libutmps.so.0.1"

# Keep only the English + Vietnamese eSpeak dictionaries and core voice data.
# The full espeak-ng-data adds ~18 MB uncompressed and pushes the LZMA
# initramfs above violet's bootloader ramdisk limit (boot falls back to
# fastboot). Nova AI voice TTS uses -v vi; en_dict stays as fallback.
if [ -d "$RF/usr/share/espeak-ng-data" ]; then
    find "$RF/usr/share/espeak-ng-data" -maxdepth 1 -name '*_dict' \
        ! -name en_dict ! -name vi_dict -delete
    rm -rf "$RF/usr/share/espeak-ng-data/voices/mb" \
           "$RF/usr/share/espeak-ng-data/mbrola_ph"
fi

cp -a "$OVL"/. "$RF"/
sed -i 's/\r$//' "$RF/init" "$RF/etc/udhcpd.conf" "$RF/etc/motd" "$RF/etc/nova-ui.conf" \
    "$RF/usr/bin/wifi-up.sh" "$RF/usr/bin/wifi-join" \
    "$RF/usr/bin/audio-probe" "$RF/usr/bin/bt-audio" \
    "$RF/usr/bin/nova-audio-route" \
    "$RF/usr/bin/usb-mode" "$RF/usr/bin/qeaf-preload" \
    "$RF/usr/bin/qeaf-install" "$RF/usr/bin/nova-fm-service" \
    "$RF/etc/wpa_supplicant.conf" 2>/dev/null || true
chmod +x "$RF/init" "$RF/usr/bin/audio-probe" "$RF/usr/bin/audio-route" "$RF/usr/bin/bt-audio" \
    "$RF/usr/bin/nova-audio-route" "$RF/usr/bin/whisper-cli" \
    "$RF/usr/bin/usb-mode" "$RF/usr/bin/qeaf-preload" \
    "$RF/usr/bin/nova-fm-service" "$RF/usr/bin/nova-fm-daemon"
chmod 0755 "$RF/usr/bin/nova-video" "$RF/usr/bin/nova-livewall" \
    "$RF/usr/bin/nova-faceid"

# OS UI component libraries in VQE format: statusbar, keyboard, clipboard,
# gesture and UI core.  Every system app, shell, Rust front-end and the QEAF
# runtime links the same resolved packages, and the .vqe packages themselves
# are installed under /usr/share/vqe so external tools/developers can inspect
# the exact component versions running on the device.
VQEOS=/mnt/d/os-system/LinuxViolet/tools/vqe-os/vqe_os.py
VQEOUT=/mnt/d/os-system/LinuxViolet/out/vqe
VQE_ROOT=/root/build/vqe-osui
echo "== packing OS UI .vqe component libraries =="
python3 -I "$VQEOS" pack --out "$VQEOUT"
rm -rf "$VQE_ROOT"
python3 -I "$VQEOS" resolve "$VQEOUT/novalinux-osui-0.1.0.vqe" "$VQE_ROOT"
python3 -I "$VQEOS" install-rootfs --src "$VQEOUT" --rootfs "$RF"
export NOVA_VQE_UI_ROOT="$VQE_ROOT"
VQE_UI_INC="$VQE_ROOT/include"
VQE_UI_LIBS="-Wl,--start-group $VQE_ROOT/lib/libnova-keyboard.a $VQE_ROOT/lib/libnova-status.a $VQE_ROOT/lib/libnova-ui.a $VQE_ROOT/lib/libnova-gesture.a $VQE_ROOT/lib/libnova-home-indicator.a $VQE_ROOT/lib/libnova-clipboard.a $VQE_ROOT/lib/libnova-volume.a $VQE_ROOT/lib/libnova-alert.a $VQE_ROOT/lib/libnova-media-volume.a $VQE_ROOT/lib/libnova-scroll.a $VQE_ROOT/lib/libnova-flashlight.a -Wl,--end-group"

# dbus-daemon drops to the messagebus user; BlueZ policy uses group bluetooth
grep -q '^messagebus:' "$RF/etc/group" || echo 'messagebus:x:100:' >> "$RF/etc/group"
grep -q '^bluetooth:' "$RF/etc/group" || echo 'bluetooth:x:101:' >> "$RF/etc/group"
grep -q '^messagebus:' "$RF/etc/passwd" || \
    echo 'messagebus:x:100:100:messagebus:/dev/null:/sbin/nologin' >> "$RF/etc/passwd"
[ -s "$RF/etc/machine-id" ] || openssl rand -hex 16 > "$RF/etc/machine-id"

# WLAN firmware + config from the stock dump; icnss/qcacld are built into the kernel
FWSRC=/mnt/d/os-system/Homo-OS/out/stock-firmware
if [ -d "$FWSRC/vendor/firmware_mnt/image" ]; then
    mkdir -p "$RF/lib/firmware" "$RF/etc/wifi" "$RF/vendor/etc/wifi"
    cp -a "$FWSRC/vendor/firmware_mnt/image/wlanmdsp.mbn" "$RF/lib/firmware/"
    cp -a "$FWSRC"/vendor/firmware_mnt/image/bdwlan.* "$RF/lib/firmware/"
    cp -a "$FWSRC/etc/wifi/WCNSS_qcom_cfg.ini" "$RF/etc/wifi/"
    cp -a "$FWSRC/etc/wifi/WCNSS_qcom_cfg.ini" "$RF/vendor/etc/wifi/"
    # qcacld looks for wlan/qca_cld/WCNSS_qcom_cfg.ini under firmware_class.path
    mkdir -p "$RF/lib/firmware/wlan/qca_cld"
    cp -a "$FWSRC/etc/wifi/WCNSS_qcom_cfg.ini" "$RF/lib/firmware/wlan/qca_cld/"
    sed -i 's/\r$//' "$RF/etc/wifi/WCNSS_qcom_cfg.ini" "$RF/vendor/etc/wifi/WCNSS_qcom_cfg.ini" \
        "$RF/lib/firmware/wlan/qca_cld/WCNSS_qcom_cfg.ini"
    # firmware_class.path is /vendor/firmware, point it at the files above
    ln -sfn ../lib/firmware "$RF/vendor/firmware"
    # ADSP (lpass) firmware; the kernel boots it only when /dev/subsys_adsp is
    # opened by a client, so this just makes the image self-contained
    cp -a "$FWSRC"/vendor/firmware_mnt/image/adsp.* "$RF/lib/firmware/"
else
    echo "warning: stock firmware dump not found, WLAN will not start"
fi

# Adreno 612 GPU firmware for KGSL: SQE microcode (a630_sqe.fw) + zap shader
# (a612_zap.*) + rgmu. Without them kgsl-3d0 fails init with
# request_firmware(a630_sqe.fw) -11 and Vulkan/Turnip cannot enumerate a device.
ADRENO_FW=/root/build/lineage-vendor/fw
if [ -d "$ADRENO_FW" ]; then
    mkdir -p "$RF/lib/firmware"
    cp -a "$ADRENO_FW"/a630_sqe.fw "$ADRENO_FW"/a612_rgmu.bin \
        "$ADRENO_FW"/a612_zap.* "$RF/lib/firmware/"
else
    echo "warning: Adreno firmware dir $ADRENO_FW not found, GPU will fail to init"
fi

# Turnip (Vulkan over KGSL) runtime for Adreno 612, stripped staging build.
# GLES/EGL: the freedreno gallium driver cannot work on this kernel (needs
# drm/msm GPU); Turnip speaks KGSL directly, so Vulkan is the hardware path
# and OpenGL ES goes through Mesa Zink on top of Turnip (GLES 3.2, see
# docs/GPU_CPU_AUDIT_2026-12-31.md §6).
GPU_STAGE=/root/build/gpu-stage
if [ -d "$GPU_STAGE/usr/lib" ]; then
    mkdir -p "$RF/usr/lib" "$RF/usr/share/vulkan/icd.d" "$RF/usr/bin"
    for f in libvulkan_freedreno.so libvulkan.so.1.4.363 libgallium-26.3.2.so \
             libEGL.so.1.0.0 libGLESv2.so.2.0.0 libdrm.so.2.134.0; do
        install -m 0644 "$GPU_STAGE/usr/lib/$f" "$RF/usr/lib/$f"
        aarch64-linux-gnu-strip --strip-unneeded "$RF/usr/lib/$f" 2>/dev/null || true
    done
    ln -sfn libvulkan.so.1.4.363 "$RF/usr/lib/libvulkan.so.1"
    ln -sfn libEGL.so.1.0.0 "$RF/usr/lib/libEGL.so.1"
    ln -sfn libGLESv2.so.2.0.0 "$RF/usr/lib/libGLESv2.so.2"
    ln -sfn libdrm.so.2.134.0 "$RF/usr/lib/libdrm.so.2"
    install -m 0755 "$GPU_STAGE/usr/bin/kgsl_vk_probe" "$RF/usr/bin/kgsl_vk_probe"
    aarch64-linux-gnu-strip --strip-unneeded "$RF/usr/bin/kgsl_vk_probe" 2>/dev/null || true
    cat > "$RF/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json" <<'ICDEOF'
{
  "file_format_version": "1.0.0",
  "ICD": {
    "library_path": "/usr/lib/libvulkan_freedreno.so",
    "api_version": "1.4.363"
  }
}
ICDEOF
    # kgsl_vk_probe dlopens ./libvulkan_freedreno.so; wrap it from /usr/lib
    cat > "$RF/usr/bin/gpu-vk-probe" <<'WRAPEOF'
#!/bin/sh
cd /usr/lib && LD_LIBRARY_PATH=/usr/lib exec /usr/bin/kgsl_vk_probe "$@"
WRAPEOF
    chmod 0755 "$RF/usr/bin/gpu-vk-probe"
    # GLES/EGL probes (Mesa Zink over Turnip-KGSL), built by
    # tools/gpu/build_vqg_gles.sh when the Mesa headers + zig are present.
    if [ -f /root/build/mesa/gl-include/EGL/egl.h ] && [ -x /root/zig/zig ]; then
        ( cd /mnt/d/os-system/LinuxViolet && bash tools/gpu/build_vqg_gles.sh ) >/dev/null 2>&1 || true
        for b in vqg_gles_test gles_frame_test egl_info; do
            if [ -x "/mnt/d/os-system/LinuxViolet/out/gpu/$b" ]; then
                install -m 0755 "/mnt/d/os-system/LinuxViolet/out/gpu/$b" "$RF/usr/bin/$b"
                aarch64-linux-gnu-strip --strip-unneeded "$RF/usr/bin/$b" 2>/dev/null || true
            fi
        done
    fi
else
    echo "warning: GPU staging dir $GPU_STAGE not found, Turnip not packaged"
fi

# GPT helper for the userdata store
install -m 0755 /root/build/gptnames-aarch64 "$RF/usr/bin/gptnames"

# media session daemon + CLI controller (system Now Playing arbitration)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/nova-media" \
    /mnt/d/os-system/LinuxViolet/tools/media/nova-media-daemon.c
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I/mnt/d/os-system/LinuxViolet/tools \
    -o "$RF/usr/bin/mediactl" \
    /mnt/d/os-system/LinuxViolet/tools/media/mediactl.c \
    /mnt/d/os-system/LinuxViolet/tools/media/nova-media.c
# Standalone players opened by NovaFiles taps — Rust builds from
# tools/media-rs (native local playback; web media stays JS/HTML5 in
# the browser). Music: static gnu binary. Video: musl-dynamic binary
# (/usr/bin/nova-video-bin) because it dlopens the FFmpeg libraries in
# /opt/ffmpeg/lib; /usr/bin/nova-video is the overlay wrapper script
# that sets LD_LIBRARY_PATH and execs it.
#
# Host prerequisites (auto-fetched when missing):
#   * rustup target aarch64-unknown-linux-musl
#   * zig 0.15.1 at /root/zig (+ /root/zigcc-aarch64.sh linker wrapper)
#   * /lib/ld-musl-aarch64.so.1 (from the Alpine musl apk; zig cc needs
#     the file present at link time to record the right interpreter)
#   * libclang for nova-media's bindgen step
export PATH="/root/.cargo/bin:$PATH"
if [ ! -x /root/zig/zig ]; then
    echo "fetching zig 0.15.1 for the musl video-player link..."
    ( cd /tmp && curl -sfLO https://ziglang.org/download/0.15.1/zig-x86_64-linux-0.15.1.tar.xz \
        && tar xf zig-x86_64-linux-0.15.1.tar.xz \
        && rm -rf /root/zig && mv zig-x86_64-linux-0.15.1 /root/zig ) \
        || { echo "zig fetch failed (needed for nova-video musl link)"; exit 1; }
fi
if [ ! -f /root/zigcc-aarch64.sh ]; then
    cat > /root/zigcc-aarch64.sh <<'EOS'
#!/bin/bash
args=()
for a in "$@"; do
  case "$a" in
    -Wl,--fix-cortex-a53-843419) ;;
    *) args+=("$a") ;;
  esac
done
exec /root/zig/zig cc -target aarch64-linux-musl -dynamic-linker /lib/ld-musl-aarch64.so.1 "${args[@]}"
EOS
    chmod +x /root/zigcc-aarch64.sh
fi
if [ ! -f /lib/ld-musl-aarch64.so.1 ]; then
    MUSL_APK=$(curl -s "$BASE/" | grep -oE 'musl-[0-9][^"<]*\.apk' | sort -u | tail -1)
    [ -n "$MUSL_APK" ] || { echo "/lib/ld-musl-aarch64.so.1 missing and musl apk lookup failed"; exit 1; }
    ( cd /tmp && curl -sfLO "$BASE/$MUSL_APK" && tar xzf "$MUSL_APK" lib/ld-musl-aarch64.so.1 \
        && cp lib/ld-musl-aarch64.so.1 /lib/ ) \
        || { echo "musl loader fetch failed"; exit 1; }
fi
rustup target add aarch64-unknown-linux-musl >/dev/null 2>&1 || true
command -v clang >/dev/null || { echo "libclang missing (apt install libclang-dev) — needed by nova-media bindgen"; exit 1; }
MEDIARS=/mnt/d/os-system/LinuxViolet/tools/media-rs
( cd "$MEDIARS" && NOVA_VQE_UI_ROOT="$VQE_ROOT" cargo build --release --target aarch64-unknown-linux-gnu -p nova-music-player )
install -m 0755 "$MEDIARS/target/aarch64-unknown-linux-gnu/release/nova-music-player" \
    "$RF/usr/bin/nova-music-player"
( cd "$MEDIARS" && \
  CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER=/root/zigcc-aarch64.sh \
  RUSTFLAGS="-C target-feature=-crt-static -C link-self-contained=no" \
  NOVA_VQE_UI_ROOT="$VQE_ROOT" \
  cargo build --release --target aarch64-unknown-linux-musl -p nova-video -p nova-livewall )
install -m 0755 "$MEDIARS/target/aarch64-unknown-linux-musl/release/nova-video" \
    "$RF/usr/bin/nova-video-bin"
install -m 0755 "$MEDIARS/target/aarch64-unknown-linux-musl/release/nova-livewall" \
    "$RF/usr/bin/nova-livewall-bin"

# Rust driver/firmware bridge (tools/drives-rs): HAL census, firmware parser,
# protocol codecs and qeaf_drives_api(), static aarch64 musl (rust-lld).
DRIVERSRS=/mnt/d/os-system/LinuxViolet/tools/drives-rs
( cd "$DRIVERSRS" && cargo build --release --target aarch64-unknown-linux-musl -p drv-os --bin nova-drives )
install -m 0755 "$DRIVERSRS/target/aarch64-unknown-linux-musl/release/nova-drives" \
    "$RF/usr/bin/nova-drives"

# VQE shell: the only launcher UI (VQGraphies engine, no LVGL).
mkdir -p "$RF/usr/share/fonts" "$RF/usr/share/doc/nova"
cp -a /mnt/d/os-system/LinuxViolet/tools/ui-kit/fonts/Roboto-wd75.ttf \
    "$RF/usr/share/fonts/Roboto.ttf"
cp -a /mnt/d/os-system/LinuxViolet/tools/ui-kit/fonts/MaterialIcons-Regular.ttf \
    "$RF/usr/share/fonts/MaterialIcons.ttf"
cp -a /mnt/d/os-system/LinuxViolet/tools/bootui/fonts/DejaVuSansMono.ttf \
    "$RF/usr/share/fonts/DejaVuSansMono.ttf"
# Font families offered by Settings > Display > Customize. Montserrat from
# the VQGraphies engine fonts has Vietnamese precomposed glyphs (969 cmap
# entries); Ubuntu comes from the boot UI.
cp -a /mnt/d/os-system/LinuxViolet/tools/vqgraphies/engine/fonts/Montserrat-Medium.ttf \
    "$RF/usr/share/fonts/Montserrat-Medium.ttf"
cp -a /mnt/d/os-system/LinuxViolet/tools/bootui/fonts/Ubuntu.ttf \
    "$RF/usr/share/fonts/Ubuntu.ttf"
mkdir -p "$RF/usr/share/wallpapers"
cp -a /mnt/d/os-system/LinuxViolet/tools/ui-kit/wallpapers/nova.jpg \
    "$RF/usr/share/wallpapers/nova.jpg"
cp -a /mnt/d/os-system/LinuxViolet/tools/ui-kit/fonts/OFL.txt \
    "$RF/usr/share/doc/nova/font-OFL.txt"
[ -f /mnt/d/os-system/LinuxViolet/tools/ui-kit/fonts/MaterialIcons-LICENSE.txt ] && \
    cp -a /mnt/d/os-system/LinuxViolet/tools/ui-kit/fonts/MaterialIcons-LICENSE.txt \
        "$RF/usr/share/doc/nova/font-MaterialIcons-LICENSE.txt"
cp -a /mnt/d/os-system/LinuxViolet/tools/bootui/fonts/DejaVu-LICENSE.txt \
    "$RF/usr/share/doc/nova/font-DejaVu-LICENSE.txt"
# Boot terminal drawn before the VQE shell: monospace black console with the
# boot log and driver compatibility checks.
aarch64-linux-gnu-gcc-12 -static -O2 -s \
    -DNOVA_BOOT_FONT='"/usr/share/fonts/DejaVuSansMono.ttf"' \
    -DNOVA_BOOT_FALLBACK_FONT='"/usr/share/fonts/Roboto.ttf"' \
    -o "$RF/usr/bin/nova-boot" \
    /mnt/d/os-system/LinuxViolet/tools/bootui/nova-boot.c -lm
VQGDIR=/mnt/d/os-system/LinuxViolet/tools/vqgraphies
# The renderer per-pixel blend loops are the hot path of every frame; -Os
# leaves them scalar and poorly scheduled, so build this file at -O3.
for vqo in vqe_draw vqe_font vqe_path; do
    aarch64-linux-gnu-gcc-12 -static -O3 -c \
        -I"$VQGDIR/include" -I"$VQGDIR/engine" -I"$VQGDIR" -I"$VQGDIR/src" \
        -o "/tmp/${vqo}_O3.o" "$VQGDIR/engine/${vqo}.c" || exit 1
done
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQGDIR/include" -I"$VQGDIR/engine" -I"$VQGDIR" -I"$VQGDIR/src" \
    -I/mnt/d/os-system/LinuxViolet/tools/shell \
    -I/mnt/d/os-system/LinuxViolet/tools/shell-vq \
    -I"$VQE_UI_INC" -I/mnt/d/os-system/LinuxViolet/tools/launcher/icons \
    -I/mnt/d/os-system/LinuxViolet/tools \
    -I/mnt/d/os-system/LinuxViolet/tools/qeaf/include \
    -DNOVA_UI_NO_TTF \
    -DNOVA_FONT_FILE='"/usr/share/fonts/Roboto.ttf"' \
    -DNOVA_ICON_FONT_FILE='"/usr/share/fonts/MaterialIcons.ttf"' \
    -o "$RF/usr/bin/nova-shell" \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/nova-shell-vq.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_home.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_system.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_chrome.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_wifi.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_oobe.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_faceid.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/keypad_ui.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/screens_phone.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/feedback_vq.c \
    /mnt/d/os-system/LinuxViolet/tools/shell-vq/folders.c \
    /mnt/d/os-system/LinuxViolet/tools/shell/shell_core.c \
    /mnt/d/os-system/LinuxViolet/tools/shell/shell_icons.c \
    "$VQGDIR"/src/*.c \
    "$VQGDIR/engine/vqe.c" /tmp/vqe_draw_O3.o \
    /tmp/vqe_font_O3.o "$VQGDIR/engine/vqe_display.c" \
    /tmp/vqe_path_O3.o \
    $VQE_UI_LIBS -lm

# local AI runtime: aarch64 static llama-server built from
# /root/llama-preui with -march=armv8.2-a+dotprod+fp16 (see BUILD_SYSTEM.md)
if [ -x /root/llama-preui/build/bin/llama-server ]; then
    install -m 0755 /root/llama-preui/build/bin/llama-server "$RF/usr/bin/llama-server"
else
    echo "warning: llama-server not built, assistant runs without local AI"
fi

# QEAF native ABI v2-v9 runtime + signed package verifier/installer
bash /mnt/d/os-system/LinuxViolet/tools/qeaf/build.sh "$RF/usr/bin/qeaf-run"
bash /mnt/d/os-system/LinuxViolet/tools/qeaf/build-verify.sh "$RF/usr/bin/qeaf-verify"
install -m 0755 /mnt/d/os-system/LinuxViolet/rootfs-overlay/usr/bin/qeaf-install \
    "$RF/usr/bin/qeaf-install"

# MTP responder (USB file transfer over FunctionFS)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/mtp-responder" \
    /mnt/d/os-system/LinuxViolet/tools/mtp/mtp-responder.c -lpthread

# Bluetooth HCI attach helper
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/btattach" \
    /mnt/d/os-system/LinuxViolet/tools/bt/btattach.c

# WCN3990 boot pre-loader: downloads the RAM patch (when the chip lost it
# after a cold boot) and the NVM (incl. FM NVM) with tag 17 fixed to
# 115200 baud / SIBS off, before btattach attaches the HCI line discipline.
/root/zig/zig cc -target aarch64-linux-musl -O2 -s -static \
    -o "$RF/usr/bin/qca-fwload" \
    /mnt/d/os-system/LinuxViolet/tools/bt/qca-fwload.c

# FM radio control CLI for /dev/radio0 (qca-fm V4L2 driver)
/root/zig/zig cc -target aarch64-linux-musl -O2 -s -static \
    -o "$RF/usr/bin/fmctl" \
    /mnt/d/os-system/LinuxViolet/tools/fm/fmctl.c

# BlueZ pairing agent: every org.bluez.Agent1 request becomes a shell modal
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/nova-btagent" \
    /mnt/d/os-system/LinuxViolet/tools/bt/nova-btagent.c

# Fingerprint provider: the only process that owns the FPC1020 trustlet
# (loaded through /dev/qseecom). Serves enroll/verify/list/remove over a Unix
# socket for the shell, system apps and the CLI, and still vibrates on touch.
# nova-fptouch stays as the legacy name used by init. Static musl (zig) like
# the keyboard-voice helper so the QSEECOM/ION ioctls do not drag in glibc.
/root/zig/zig cc -target aarch64-linux-musl -Os -s -static \
    -o "$RF/usr/bin/nova-fingerprint" \
    /mnt/d/os-system/LinuxViolet/tools/fingerprint/fptouch.c \
    /mnt/d/os-system/LinuxViolet/tools/fingerprint/fp_ta.c
ln -sf nova-fingerprint "$RF/usr/bin/nova-fptouch"

# Encrypted vault (ChaCha20-Poly1305, key wrapped by the Settings PIN): keeps
# files/photos/videos the user locks in Files/Gallery under /opt/vault.
/root/zig/zig cc -target aarch64-linux-musl -O2 -s -static \
    -o "$RF/usr/bin/nova-vault" \
    /mnt/d/os-system/LinuxViolet/tools/vault/vault.c

# Bluetooth HAL diagnostics (raw HCI socket, no BlueZ/D-Bus)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/bt_diag" \
    /mnt/d/os-system/LinuxViolet/tools/bt/hal/bt_diag.c \
    /mnt/d/os-system/LinuxViolet/tools/bt/hal/qeaf_bt_hal.c

# web browser fallback (Qeafbrowser engine port + nova-ui front-end +
# QuickJS, no Chromium). Installed as nova-browser-c; the default
# NovaBrowser is the Gecko-based app under /opt/apps/novabrowser.
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQE_UI_INC" \
    -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
    -I/mnt/d/os-system/LinuxViolet/tools/browser/vendor \
    -o "$RF/usr/bin/nova-browser-c" \
    /mnt/d/os-system/LinuxViolet/tools/browser/main.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/wml.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/js.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/vendor/quickjs.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/vendor/dtoa.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/vendor/libregexp.c \
    /mnt/d/os-system/LinuxViolet/tools/browser/vendor/libunicode.c \
    $VQE_UI_LIBS -lm

# Nova Browser Core (Rust, non-Chromium). Built ahead of time with
# tools/browser-rs/build.sh (static, aarch64-unknown-linux-gnu); nova-browser-c
# stays in the image until the Rust core passes on-device acceptance.
NOVA_RS_BIN=/mnt/d/os-system/LinuxViolet/tools/browser-rs/target/aarch64-unknown-linux-gnu/release/nova-browser
if [ -x "$NOVA_RS_BIN" ]; then
    install -m 0755 "$NOVA_RS_BIN" "$RF/usr/bin/nova-browser"
else
    echo "WARN: $NOVA_RS_BIN missing; run tools/browser-rs/build.sh" >&2
fi

# USB camera app (UVC): preview, JPEG photos, MJPEG/YUY2 AVI recording
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQE_UI_INC" \
    -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
    -I/mnt/d/os-system/LinuxViolet/tools/camera \
    -I/mnt/d/os-system/LinuxViolet/tools/faceid \
    -o "$RF/usr/bin/nova-camera" \
    /mnt/d/os-system/LinuxViolet/tools/camera/main.c \
    /mnt/d/os-system/LinuxViolet/tools/camera/cam.c \
    /mnt/d/os-system/LinuxViolet/tools/camera/nova-isp.c \
    /mnt/d/os-system/LinuxViolet/tools/faceid/faceid.c \
    /mnt/d/os-system/LinuxViolet/tools/faceid/faceid_cli.c \
    $VQE_UI_LIBS -lm

# Files / Gallery / Music / Calendar / Weather apps (UI kit front-ends, standalone binaries)
for app in files gallery music calendar weather wallpaper; do
    extra=""
    [ "$app" = music ] && extra="/mnt/d/os-system/LinuxViolet/tools/media/nova-media.c"
    aarch64-linux-gnu-gcc-12 -static -Os -s \
        -I"$VQE_UI_INC" \
        -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
        -I/mnt/d/os-system/LinuxViolet/tools/camera \
        -I/mnt/d/os-system/LinuxViolet/tools/media \
        -o "$RF/usr/bin/nova-$app" \
        "/mnt/d/os-system/LinuxViolet/tools/$app/main.c" $extra \
        $VQE_UI_LIBS -lm
done

# IoT console app: ESP32 / ESP32-S3 / ESP32-C6 over Wi-Fi, Bluetooth and
# USB Type-C (transports in tools/iot/iot_*.c, UI in tools/iot/main.c)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQE_UI_INC" \
    -I/mnt/d/os-system/LinuxViolet/tools/iot \
    -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
    -o "$RF/usr/bin/nova-iot" \
    /mnt/d/os-system/LinuxViolet/tools/iot/main.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_core.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_link.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_ble.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_wifi.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_bt.c \
    /mnt/d/os-system/LinuxViolet/tools/iot/iot_usb.c \
    $VQE_UI_LIBS -lm

# Nova AI: local chatbox + OS/device agent on the bundled GGUF model
# (llama-server) and nova-mcp, the MCP server exposing the same tool
# table on 127.0.0.1:7331. Sources in tools/nova-ai (docs/nova-ai.md).
NAI=/mnt/d/os-system/LinuxViolet/tools/nova-ai
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQE_UI_INC" \
    -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
    -I"$NAI" \
    -o "$RF/usr/bin/nova-ai" \
    "$NAI/main.c" "$NAI/ai_agent.c" "$NAI/ai_intent.c" \
    "$NAI/ai_mcp.c" "$NAI/ai_tools.c" "$NAI/ai_json.c" \
    "$NAI/ai_http.c" "$NAI/ai_parse.c" "$NAI/ai_voice.c" \
    $VQE_UI_LIBS -lm -pthread
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$NAI" \
    -o "$RF/usr/bin/nova-mcp" \
    "$NAI/nova-mcp.c" "$NAI/ai_mcp.c" "$NAI/ai_tools.c" \
    "$NAI/ai_json.c" "$NAI/ai_http.c"

# Native Qualcomm camera control (CAM_REQ_MGR / cam-sensor / cam-csiphy)
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -o "$RF/usr/bin/camctl" \
    /mnt/d/os-system/LinuxViolet/tools/camera/camctl.c

# Hardware control + diagnostics: torch, haptics, battery, cpufreq, kgsl,
# thermal, storage, USB, suspend, sensors, radios.
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I"$VQE_UI_INC" \
    -o "$RF/usr/bin/nova-hw" \
    /mnt/d/os-system/LinuxViolet/tools/hw/nova-hw.c $VQE_UI_LIBS -lm

# Keyboard voice dictation worker: microphone -> nova-audio-route mic ->
# arecord -> whisper-cli; the shared keyboard mic button (nova-kb-voice.h)
# starts it detached and inserts the recognized text into the focused field.
# Static musl keeps the helper ~46 KB (a glibc-static build is ~600 KB and
# would eat the initramfs headroom); /root/zig is fetched earlier in this script.
/root/zig/zig cc -target aarch64-linux-musl -Os -s -static \
    -o "$RF/usr/bin/nova-kb-voice" \
    /mnt/d/os-system/LinuxViolet/tools/keyboard-voice/main.c -lm

# Native SSC/QMI sensor daemon (accel, gyro, ambient light, proximity, auto-rotate)
/root/zig/zig cc -target aarch64-linux-musl -Os -s -static \
    -o "$RF/usr/bin/nova-sensord" \
    /mnt/d/os-system/LinuxViolet/tools/sensors/nova-sensord.c -lm
install -m 0755 /mnt/d/os-system/LinuxViolet/rootfs-overlay/usr/bin/sensor-start.sh \
    "$RF/usr/bin/sensor-start.sh"

# Fastboot Shell UI (touch terminal) + fastboot-compatible on-device shim
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I /mnt/d/os-system/LinuxViolet/tools/fastboot-shell \
    -o "$RF/usr/bin/fastboot-shell" \
    /mnt/d/os-system/LinuxViolet/tools/fastboot-shell/fastboot-shell.c
install -m 0755 /mnt/d/os-system/LinuxViolet/tools/fastboot-shell/fastboot \
    "$RF/usr/bin/fastboot"

# Wi-Fi userland: QRTR stack, WLFW BDF/cal client, wpa_supplicant + iw
for b in qrtr-ns rmtfs tqftpserv pd-mapper wlfwprobe; do
    install -m 0755 "/mnt/d/os-system/LinuxViolet/out/$b" "$RF/usr/bin/$b"
done
WPKG=/root/build/wlan-pkgs
install -m 0755 "$WPKG/wproot/sbin/wpa_supplicant" "$RF/sbin/wpa_supplicant"
install -m 0755 "$WPKG/wproot/sbin/wpa_cli" "$RF/sbin/wpa_cli"
install -m 0755 "$WPKG/wproot/sbin/wpa_passphrase" "$RF/sbin/wpa_passphrase"
install -m 0755 "$WPKG/wproot/usr/sbin/iw" "$RF/usr/sbin/iw"
mkdir -p "$RF/usr/lib" "$RF/lib/firmware"
for l in libnl-3.so.200 libnl-genl-3.so.200 libpcsclite.so.1 \
         libpcsclite_real.so.1 libdbus-1.so.3 libssl.so.3 libcrypto.so.3; do
    cp -L "$WPKG/wproot/usr/lib/$l" "$RF/usr/lib/$l"
done
cp -L "$WPKG/wproot/lib/firmware/regulatory.db" "$RF/lib/firmware/"
cp -L "$WPKG/wproot/lib/firmware/regulatory.db.p7s" "$RF/lib/firmware/"
chmod +x "$RF/usr/bin/wifi-up.sh" "$RF/usr/bin/wifi-join" \
    "$RF/usr/bin/time-sync" "$RF/usr/bin/weather-sync"

printf 'STORE_BASE=http://192.168.42.2:8000/apps\n' > "$RF/etc/nova-ui.conf"
for t in init usr/bin/nova-boot usr/bin/nova-shell usr/bin/gptnames \
         usr/bin/nova-media usr/bin/mediactl usr/bin/nova-music-player usr/bin/nova-video usr/bin/nova-video-bin usr/bin/nova-livewall usr/bin/nova-livewall-bin usr/bin/zip \
         usr/bin/qeaf-run usr/bin/qeaf-verify usr/bin/qeaf-install \
         usr/bin/mtp-responder usr/bin/nova-browser-c usr/bin/nova-browser usr/bin/nova-camera usr/bin/camctl \
         usr/bin/nova-files usr/bin/nova-gallery usr/bin/nova-music usr/bin/nova-wallpaper \
         usr/bin/nova-calendar usr/bin/nova-weather usr/bin/nova-iot \
         usr/bin/nova-ai usr/bin/nova-mcp usr/bin/nova-audio-route \
         usr/bin/nova-kb-voice usr/bin/nova-sensord usr/bin/sensor-start.sh \
         usr/bin/fastboot-shell usr/bin/fastboot \
         usr/bin/whisper-cli usr/bin/espeak-ng \
         usr/bin/nova-hw usr/bin/nova-drives usr/bin/nova-faceid \
         usr/bin/nova-fingerprint usr/bin/nova-fptouch usr/bin/nova-vault \
         usr/bin/btattach usr/bin/bt_diag usr/bin/qca-fwload usr/bin/fmctl \
         usr/lib/bluetooth/bluetoothd usr/bin/bluetoothctl usr/bin/btmgmt \
         usr/bin/dbus-daemon usr/bin/dbus-uuidgen \
         usr/bin/bluealsad usr/bin/mpg123 usr/bin/aplay usr/bin/tinymix \
         usr/lib/libasound.so.2 usr/lib/alsa-lib/libasound_module_pcm_bluealsa.so \
         usr/bin/audio-probe usr/bin/bt-audio \
         usr/bin/wifi-up.sh usr/bin/wifi-join usr/bin/usb-mode \
         usr/bin/qeaf-preload usr/bin/nova-fm-service usr/bin/nova-fm-daemon \
         usr/bin/wlfwprobe sbin/wpa_supplicant usr/sbin/iw; do
    [ -x "$RF/$t" ] || { echo "missing: $t"; exit 1; }
done
for f in usr/share/fonts/Roboto.ttf usr/share/fonts/DejaVuSansMono.ttf \
         usr/share/fonts/Montserrat-Medium.ttf usr/share/fonts/Ubuntu.ttf \
         usr/share/wallpapers/nova.jpg \
         usr/share/qeaf/preload/vqeaf-store.vqg \
         usr/share/qeaf/preload/nova-fm-radio.vqg \
         usr/share/vqe/novalinux-osui-0.1.0.vqe \
         usr/share/vqe/installed.json; do
    [ -s "$RF/$f" ] || { echo "missing: $f"; exit 1; }
done
HASH=$(openssl passwd -6 novalinux)
[ -n "$HASH" ] || { echo "root password hash generation failed"; exit 1; }
sed -i "s|^root:[^:]*:|root:$HASH:|" "$RF/etc/shadow"
grep -q '^root:\$6\$' "$RF/etc/shadow" || {
    echo "root password was not applied"; exit 1; }
grep '^root:' "$RF/etc/shadow"
mkdir -p "$RF/etc/dropbear" "$RF/proc" "$RF/sys" "$RF/dev" "$RF/tmp" "$RF/run"
ln -sf ../usr/lib/libz.so.1 "$RF/lib/libz.so.1"
ln -sf ../usr/lib/libutmps.so.0.1 "$RF/lib/libutmps.so.0.1"
ls -la "$RF/lib/libz.so.1" "$RF/lib/libutmps.so.0.1"

cd "$RF"
find . -print0 | cpio --null -o -H newc 2>/dev/null | xz --format=lzma -9 -c > "$OUT"
ls -la "$OUT"

# xz has produced a corrupt tail here on some runs even though the writer
# exited 0 (observed twice on 2026-12-15). Verify the stream before it is
# packed into a boot image; a bad initramfs is unbootable. Repacking from the
# same tree has produced a valid stream every time.
sync
if ! xz --format=lzma -t "$OUT" 2>/dev/null; then
    echo "warning: initramfs failed xz -t; repacking"
    find . -print0 | cpio --null -o -H newc 2>/dev/null \
        | xz --format=lzma -9 -c > "$OUT.repack"
    xz --format=lzma -t "$OUT.repack"
    mv -f "$OUT.repack" "$OUT"
fi
ls -la "$OUT"
