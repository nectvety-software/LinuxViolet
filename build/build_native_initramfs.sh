#!/bin/bash
# Build the Alpine-free Nova Native initramfs from Rust artifacts.
#
# No Alpine minirootfs, no apk, no Alpine repository: the only libc for the
# Rust binaries is the musl that ships with the Rust aarch64-unknown-linux-musl
# target, and every Rust binary is built by build/build_native_userspace.sh.
#
# NATIVE_GUI=1 additionally packages the existing static VQE shell and QEAF
# runtime (built from this repo's sources by the legacy build script) plus the
# system fonts: still zero Alpine files in the image, but the C GUI binaries
# are a transitional dependency on the legacy build pipeline.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${NATIVE_PROFILE:-release}
BINDIR=$ROOT/out/native/$PROFILE
STAGE=${NATIVE_STAGE:-/tmp/nova-native-rootfs}
GUI=${NATIVE_GUI:-0}
SSH=${NATIVE_SSH:-0}
HW=${NATIVE_HW:-0}
WIFI=${NATIVE_WIFI:-0}
MESA=${NATIVE_MESA:-0}
MEDIA=${NATIVE_MEDIA:-0}
TURNIP=${NATIVE_TURNIP:-0}
GPU=${NATIVE_GPU:-0}
RECOVERY=${NATIVE_RECOVERY:-0}
SSH_DIR=$ROOT/out/native/ssh
DRV_DIR=$ROOT/out/native/drivers
LEGACY_RF=${NATIVE_LEGACY_ROOTFS:-/root/build/rootfs}
MUSL_DYN=${MUSL_DYN_ROOT:-/root/build/musl-dyn/root}
MESA_STAGE=${MESA_STAGE:-/root/build/mesa/stage}
FFMPEG_STAGE=${FFMPEG_STAGE:-/root/build/ffmpeg/root}
GPU_STAGE=${GPU_STAGE:-/root/build/gpu-stage}
OUT=${NATIVE_INITRAMFS_OUT:-$ROOT/out/native/initramfs-nova-native$([ "$GUI" = 1 ] && echo -gui).cpio.lzma}
MANIFEST_OUT=$OUT.manifest.txt
BINS=(nova-init nova-serviced nova-service-cli nova-console nova-ui nova-netd nova-wifid nova-hwd nova-aplay nova-bt nova-sh-utils wifi-join nova-klog nova-watchdog nova-app qeaf-install nova-pkg nova-recovery usb-mode nova-sdcard nova-mtp nova-btattach bluetoothctl audio-route nova-audio-route nova-audiod nova-qrtr-ns nova-wlfwprobe wpa_cli aplay arecord volume-set nova-telephony nova-cam nova-camraw novacam nova-netprobe nova-flash)
GUI_BINS=(nova-shell qeaf-run qeaf-verify)

for b in "${BINS[@]}"; do
    [ -x "$BINDIR/$b" ] || {
        echo "missing $BINDIR/$b - run build/build_native_userspace.sh first" >&2
        exit 1
    }
done
if [ "$GUI" = "1" ]; then
    for b in "${GUI_BINS[@]}"; do
        [ -x "$LEGACY_RF/usr/bin/$b" ] || {
            echo "missing $LEGACY_RF/usr/bin/$b - run build/make_rootfs.sh first" >&2
            exit 1
        }
    done
fi
if [ "$SSH" = "1" ]; then
    [ -x "$SSH_DIR/dropbear" ] || {
        echo "missing $SSH_DIR/dropbear - run build/build_dropbear.sh first" >&2
        exit 1
    }
fi
if [ "$HW" = "1" ]; then
    [ -x "$DRV_DIR/nova-drives" ] || {
        echo "missing $DRV_DIR/nova-drives - run build/build_native_drivers.sh first" >&2
        exit 1
    }
fi
if [ "$GPU" = "1" ]; then
    for f in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so \
             libvulkan.so.1.4.363 libvulkan_freedreno.so libdrm.so.2.134.0; do
        [ -f "$GPU_STAGE/usr/lib/$f" ] || {
            echo "missing $GPU_STAGE/usr/lib/$f - stage the GPU runtime first" >&2
            exit 1
        }
    done
    [ -f "$GPU_STAGE/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json" ] || {
        echo "missing GPU Vulkan ICD manifest in $GPU_STAGE" >&2
        exit 1
    }
fi
command -v cpio >/dev/null || { echo "missing cpio" >&2; exit 1; }
command -v xz >/dev/null || { echo "missing xz" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE"/proc "$STAGE"/sys "$STAGE"/dev "$STAGE"/tmp "$STAGE"/run \
         "$STAGE"/etc/nova/services "$STAGE"/etc/nova/nvpkg-keys \
         "$STAGE"/usr/bin "$STAGE"/usr/share/nova "$STAGE"/opt "$STAGE"/var/log \
         "$STAGE"/lib/firmware "$STAGE"/modem "$STAGE"/btfw \
         "$STAGE"/mnt/sdcard "$STAGE"/readwrite "$STAGE"/var/lib/tqftpserv
chmod 1777 "$STAGE/tmp"
chmod 0777 "$STAGE/readwrite"

for b in "${BINS[@]}"; do
    install -m 0755 "$BINDIR/$b" "$STAGE/usr/bin/$b"
done
# novacam (camera app) is dynamically linked against musl so it can dlopen
# the shipped FFmpeg runtime for JPEG photos and MP4 video. Stage the loader
# it needs; the FFmpeg libraries themselves follow with NATIVE_MEDIA=1.
if readelf -l "$STAGE/usr/bin/novacam" 2>/dev/null | grep -q 'interpreter'; then
    if [ ! -f "$STAGE/usr/lib/libc.so" ]; then
        [ -f "$MUSL_DYN/usr/lib/libc.so" ] || {
            echo "missing $MUSL_DYN/usr/lib/libc.so (needed by dynamic novacam)" >&2
            exit 1
        }
        mkdir -p "$STAGE/lib" "$STAGE/usr/lib"
        install -m 0755 "$MUSL_DYN/usr/lib/libc.so" "$STAGE/usr/lib/libc.so"
        ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    fi
    ln -sf libc.so "$STAGE/usr/lib/libc.musl-aarch64.so.1"
fi
# The VQE shell rebinds USB after resume with `sh /usr/bin/usb-mode boot`.
# Keep that path a POSIX shell script (the shell would otherwise feed the
# Rust ELF to dash and never rebind the gadget); the real binary lives next
# to it as usb-mode.bin.
mv "$STAGE/usr/bin/usb-mode" "$STAGE/usr/bin/usb-mode.bin"
cat > "$STAGE/usr/bin/usb-mode" <<'EOF'
#!/bin/sh
exec /usr/bin/usb-mode.bin "$@"
EOF
chmod 0755 "$STAGE/usr/bin/usb-mode"
# App run.sh scripts use dirname/basename; provide them without BusyBox.
if [ -x "$STAGE/usr/bin/nova-sh-utils" ]; then
    ln -sf nova-sh-utils "$STAGE/usr/bin/dirname"
    ln -sf nova-sh-utils "$STAGE/usr/bin/basename"
fi

# Speaker amplifier calibration (TAS2563) and WLAN driver configuration
# (WCNSS_qcom_cfg.ini under wlan/qca_cld). All bundled firmware comes from
# the explicit rootfs-overlay; the modem/bluetooth partitions are mounted at
# runtime by nova-init for the vendor images.
mkdir -p "$STAGE/lib/firmware"
if [ -d "$ROOT/rootfs-overlay/lib/firmware" ]; then
    cp -a "$ROOT/rootfs-overlay/lib/firmware/." "$STAGE/lib/firmware/"
fi
# Firmware bundled into Nova Native must come from the explicit overlay. The
# legacy rootfs is only a comparison source. nova-init mounts the phone's
# official modem/bluetooth partitions read-only and exposes those files at
# runtime; no vendor blob is copied out of the legacy rootfs here.
# The kernel execs /init before anything else.
install -m 0755 "$BINDIR/nova-init" "$STAGE/init"

# POSIX shell (dash, upstream) so QEAF run.sh launchers and background
# commands work without BusyBox.
DASH=$ROOT/out/native/shell/dash
mkdir -p "$STAGE/bin"
if [ -x "$DASH" ]; then
    install -m 0755 "$DASH" "$STAGE/bin/dash"
    ln -sf dash "$STAGE/bin/sh"
else
    echo "warning: dash missing (build/build_dash.sh); run.sh apps will not start" >&2
fi

# musl resolves a dlopen()ed library's NEEDED entries (e.g. libavcodec needs
# libswresample.so.7) through its search path, not through the path the caller
# used, so the FFmpeg runtime directory must be on it: without this novacam
# reports "ffmpeg: unavailable (dlopen libswresample.so.7 ...)".
mkdir -p "$STAGE/etc"
cat > "$STAGE/etc/ld-musl-aarch64.path" <<'EOP'
/usr/lib/ffmpeg:/opt/ffmpeg/lib:/usr/lib:/lib
EOP

cat > "$STAGE/etc/nova/init.toml" <<'EOF'
# Nova Native initramfs. No Alpine components.
[init]
log = "/var/log/nova-init.log"
hostname = "violet-linux"
mount = true
userdata = true
shutdown_timeout_ms = 3000
recovery = ""
splash = true
usb_console = true
usb_mode = "tether"
boot_log = true
boot_logo_ms = 0
boot_log_char_ms = 1
boot_log_line_ms = 25
boot_log_ms = 1200
hardware = true

[service.serviced]
exec = "/usr/bin/nova-serviced"
args = "--config /etc/nova/services --socket /run/nova/service.sock --log /run/nova-serviced.log"
restart = "always"
critical = false

[service.netd]
exec = "/usr/bin/nova-netd"
args = "--serve"
after = "serviced"
restart = "always"
max_restarts = 1000

[service.console]
exec = "/usr/bin/nova-console"
args = "/dev/ttyGS0"
after = "serviced"
restart = "always"
max_restarts = 1000

[service.btattach]
exec = "/usr/bin/nova-btattach"
args = "/dev/ttyHS0"
after = "serviced"
restart = "never"

# nova-audiod owns the sm6150 LPASS/ADSP card: applies the WCD9375 headphone
# and TAS2563 speaker routes at boot, then brokers PCM/volume/route over
# /run/nova/audio.sock (QEAF ABI v11 and native clients). `audio-route`
# remains in the image as a manual diagnostic helper.
[service.audiod]
exec = "/usr/bin/nova-audiod"
args = "--socket /run/nova/audio.sock"
after = "serviced"
restart = "always"
max_restarts = 1000

# nova-netprobe brokers the kernel surfaces the NetProbe QEAPP needs:
# AF_PACKET capture, nl80211 scanning and raw HCI LE scanning. It listens on
# 127.0.0.1:19540 and the app reaches it through ABI v9 TCP sockets.
[service.netprobe]
exec = "/usr/bin/nova-netprobe"
args = "--port 19540"
after = "serviced"
restart = "always"
max_restarts = 1000

[service.sdcard]
exec = "/usr/bin/nova-sdcard"
after = "serviced"
restart = "always"

[service.klog]
exec = "/usr/bin/nova-klog"
after = "serviced"
restart = "always"

[service.watchdog]
exec = "/usr/bin/nova-watchdog"
after = "serviced"
restart = "on-failure"
EOF
if [ "$RECOVERY" = "1" ]; then
    # Recovery build: the VQGraphies recovery screen replaces the shell.
    install -m 0755 "$ROOT/out/native/nova-recovery-vq" \
        "$STAGE/usr/bin/nova-recovery-vq"
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.recovery]
exec = "/usr/bin/nova-recovery-vq"
after = "serviced"
restart = "always"
EOF
elif [ "$GUI" = "1" ]; then
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.shell]
exec = "/usr/bin/nova-shell"
after = "serviced"
restart = "always"
EOF
else
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.ui]
exec = "/usr/bin/nova-ui"
after = "serviced"
restart = "always"
EOF
fi

# The kernel runs /init with no arguments: this marker is the initramfs'
# explicit opt-in to PID 1 mode (a dev namespace still needs --allow-pid1).
touch "$STAGE/etc/nova/allow-pid1"

# Device nodes the kernel/init need before devtmpfs exists.
mknod -m 600 "$STAGE/dev/console" c 5 1
mknod -m 666 "$STAGE/dev/null" c 1 3
mknod -m 666 "$STAGE/dev/zero" c 1 5

if [ "$GUI" = "1" ]; then
    for b in "${GUI_BINS[@]}"; do
        install -m 0755 "$LEGACY_RF/usr/bin/$b" "$STAGE/usr/bin/$b"
    done
    # Prefer the freshly built runtime over the copy left in the legacy
    # rootfs: qeaf-run/qeaf-verify/qeaf-extract are the Container Format v1.0
    # readers (signature + delta), and qeaf-extract is what
    # `qeaf-install --profiles` uses to filter artwork at install time.
    for b in qeaf-run qeaf-verify qeaf-extract; do
        if [ -x "$ROOT/tools/qeaf/$b" ]; then
            install -m 0755 "$ROOT/tools/qeaf/$b" "$STAGE/usr/bin/$b"
        fi
    done
    # Static system apps from the same source tree, so their tiles open on the
    # native system too. Dynamic ones are skipped (they would need Alpine libs).
    SYSTEM_APPS=(nova-files nova-music nova-camera
                 nova-wallpaper nova-calendar nova-weather nova-iot nova-ai
                 nova-mcp nova-media nova-music-player nova-hw camctl mediactl nova-clip)
    # Rust Photon Gallery thay bản C (nova-gallery) từ legacy rootfs.
    install -m 0755 "$BINDIR/novagallery" "$STAGE/usr/bin/nova-gallery"
    for b in "${SYSTEM_APPS[@]}"; do
        f="$LEGACY_RF/usr/bin/$b"
        [ -x "$f" ] || continue
        if readelf -l "$f" 2>/dev/null | grep -q 'interpreter'; then
            echo "skip dynamic app: $b" >&2
            continue
        fi
        install -m 0755 "$f" "$STAGE/usr/bin/$b"
    done
    # Local AI runtime: llama-server binary (static) + wrapper that locates
    # the GGUF model in /opt/model when the service starts it without -m.
    if [ -x "$LEGACY_RF/usr/bin/llama-server" ]; then
        install -m 0755 "$LEGACY_RF/usr/bin/llama-server" "$STAGE/usr/bin/llama-server.bin"
        install -m 0755 "$ROOT/tools/nova-ai/llama-server.sh" "$STAGE/usr/bin/llama-server"
        cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.llama]
exec = "/usr/bin/llama-server"
args = "--host 127.0.0.1 --port 8080 -c 4096 -t 6 -np 1"
after = "netd"
restart = "on-failure"
max_restarts = 10
EOF
    else
        echo "warning: llama-server missing from legacy rootfs; AI runtime disabled" >&2
    fi
    if [ -x "$STAGE/usr/bin/nova-mcp" ]; then
        cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.mcp]
exec = "/usr/bin/nova-mcp"
args = "--listen 127.0.0.1:7331"
after = "netd"
restart = "always"
EOF
    fi
    mkdir -p "$STAGE/usr/share/fonts" "$STAGE/usr/share/qeaf/preload" \
             "$STAGE/opt/state" "$STAGE/opt/apps"
    cp "$ROOT/tools/ui-kit/fonts/Roboto-wd75.ttf" "$STAGE/usr/share/fonts/Roboto.ttf"
    cp "$ROOT/tools/ui-kit/fonts/MaterialIcons-Regular.ttf" \
       "$STAGE/usr/share/fonts/MaterialIcons.ttf"
    # QEAF widgets (context menus, dialogs, notifications) ask for Montserrat.
    cp "$ROOT/tools/vqgraphies/engine/fonts/Montserrat-Medium.ttf" \
       "$STAGE/usr/share/fonts/Montserrat-Medium.ttf"
    cp "$ROOT/rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp" \
       "$STAGE/usr/share/qeaf/preload/vqeaf-store.qeapp"
    if [ -f "$ROOT/out/native/gpulab.qeapp" ]; then
        cp "$ROOT/out/native/gpulab.qeapp" \
           "$STAGE/usr/share/qeaf/preload/gpulab.qeapp"
    fi
    if [ -f "$ROOT/out/native/gputest.qeapp" ]; then
        cp "$ROOT/out/native/gputest.qeapp" \
           "$STAGE/usr/share/qeaf/preload/gputest.qeapp"
    fi
    printf 'STORE_BASE=http://192.168.42.2:8000/apps\n' > "$STAGE/etc/nova-ui.conf"
    # No userdata mount in this test image: the shell would otherwise run the
    # first-boot wizard. A real image mounts /opt and uses the user's state.
    touch "$STAGE/opt/state/oobe_done"
fi

if [ "$GUI" = "1" ] && [ -x "$ROOT/out/native/camctl" ]; then
    # Patched camctl: scans video and subdev classes independently so the
    # cam_sync node (video1) is visible.
    install -m 0755 "$ROOT/out/native/camctl" "$STAGE/usr/bin/camctl"
fi

if [ "$SSH" = "1" ]; then
    mkdir -p "$STAGE/usr/sbin" "$STAGE/etc/dropbear" "$STAGE/root"
    install -m 0755 "$SSH_DIR/dropbear" "$STAGE/usr/sbin/dropbear"
    install -m 0755 "$SSH_DIR/dropbearkey" "$STAGE/usr/bin/dropbearkey"
    command -v openssl >/dev/null || {
        echo "openssl is required to hash the root password" >&2
        exit 1
    }
    HASH=$(openssl passwd -6 novalinux)
    printf 'root:x:0:0:root:/root:/usr/bin/nova-console\n' > "$STAGE/etc/passwd"
    printf 'root:%s:0:0:99999:7:::\n' "$HASH" > "$STAGE/etc/shadow"
    chmod 600 "$STAGE/etc/shadow"
    printf 'root:x:0:\n' > "$STAGE/etc/group"
    # Dropbear checks the root login shell against /etc/shells; without this
    # file every SSH login is rejected as "User 'root' has invalid shell".
    printf '/usr/bin/nova-console\n/bin/sh\n' > "$STAGE/etc/shells"
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.ssh]
exec = "/usr/sbin/dropbear"
args = "-R -p 22 -F"
after = "netd"
restart = "on-failure"
EOF
fi

if [ "$HW" = "1" ]; then
    install -m 0755 "$DRV_DIR/nova-drives" "$STAGE/usr/bin/nova-drives"
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.hal]
exec = "/usr/bin/nova-drives"
args = "hal"
restart = "never"
EOF
fi

if [ "$WIFI" = "1" ]; then
    NATIVE_STAGE="$STAGE" bash "$ROOT/build/stage_native_wifi.sh"
fi

if [ "$MESA" = "1" ]; then
    # Mesa (softpipe) for the native musl userspace, plus the dynamic musl
    # loader it needs (all built by this project, no Alpine).
    [ -f "$MUSL_DYN/usr/lib/libc.so" ] || {
        echo "missing $MUSL_DYN/usr/lib/libc.so (build musl dynamic first)" >&2
        exit 1
    }
    [ -f "$MESA_STAGE/usr/lib/libEGL.so.1.0.0" ] || {
        echo "missing staged Mesa (meson install --destdir)" >&2
        exit 1
    }
    mkdir -p "$STAGE/lib" "$STAGE/usr/lib"
    install -m 0755 "$MUSL_DYN/usr/lib/libc.so" "$STAGE/usr/lib/libc.so"
    ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    # libdrm is a NEEDED dependency of libEGL/libgallium (from the Mesa sysroot).
    DRM_SYS=${MESA_SYSROOT:-/root/build/mesa/sysroot}
    DRM_REAL=""
    for f in "$DRM_SYS"/usr/lib/libdrm.so.2.*; do
        if [ -f "$f" ]; then
            install -m 0755 "$f" "$STAGE/usr/lib/$(basename "$f")"
            DRM_REAL=$(basename "$f")
        fi
    done
    if [ -n "$DRM_REAL" ]; then
        ln -sf "$DRM_REAL" "$STAGE/usr/lib/libdrm.so.2"
    fi
    for lib in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so; do
        if [ -f "$MESA_STAGE/usr/lib/$lib" ]; then
            aarch64-linux-gnu-strip -s \
                -o "$STAGE/usr/lib/$lib" "$MESA_STAGE/usr/lib/$lib" 2>/dev/null \
                || cp "$MESA_STAGE/usr/lib/$lib" "$STAGE/usr/lib/$lib"
        fi
    done
    ln -sf libEGL.so.1.0.0 "$STAGE/usr/lib/libEGL.so.1"
    ln -sf libGLESv2.so.2.0.0 "$STAGE/usr/lib/libGLESv2.so.2"
    if [ -f "$ROOT/out/native/gpu/libcompat.so" ]; then
        install -m 0755 "$ROOT/out/native/gpu/libcompat.so" "$STAGE/usr/lib/libcompat.so"
    fi
    if [ -x "$ROOT/out/native/gpu/gles_backend_test" ]; then
        install -m 0755 "$ROOT/out/native/gpu/gles_backend_test" \
            "$STAGE/usr/bin/gles_backend_test"
        cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.glestest]
exec = "/usr/bin/gles_backend_test"
args = "/tmp/gles.ppm"
env = "VQG_BACKEND=gles"
restart = "never"
EOF
    fi
fi

if [ "$MEDIA" = "1" ]; then
    FF_LIB=$FFMPEG_STAGE/usr/lib
    [ -d "$FF_LIB" ] || {
        echo "missing $FF_LIB - run build/build_ffmpeg.sh first" >&2
        exit 1
    }
    if [ ! -f "$STAGE/usr/lib/libc.so" ]; then
        [ -f "$MUSL_DYN/usr/lib/libc.so" ] || {
            echo "missing dynamic musl" >&2
            exit 1
        }
        mkdir -p "$STAGE/lib" "$STAGE/usr/lib"
        install -m 0755 "$MUSL_DYN/usr/lib/libc.so" "$STAGE/usr/lib/libc.so"
        ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    fi
    # Legacy player binaries ask for the Alpine-style SONAME.
    ln -sf libc.so "$STAGE/usr/lib/libc.musl-aarch64.so.1"
    # Self-built FFmpeg (project musl), bind-mounted over /opt/ffmpeg/lib by
    # nova-init so the players dlopen this instead of the old Alpine copy.
    mkdir -p "$STAGE/usr/lib/ffmpeg"
    for f in "$FF_LIB"/lib*.so.*; do
        [ -f "$f" ] || continue
        [ -L "$f" ] && continue
        install -m 0755 "$f" "$STAGE/usr/lib/ffmpeg/$(basename "$f")"
    done
    for l in "$FF_LIB"/lib*.so.*; do
        [ -L "$l" ] || continue
        name=$(basename "$l")
        real=$(basename "$(readlink -f "$l")")
        [ -f "$STAGE/usr/lib/ffmpeg/$real" ] && ln -sf "$real" "$STAGE/usr/lib/ffmpeg/$name"
    done
    for b in nova-music-player nova-video-bin nova-livewall-bin nova-media \
             mediactl nova-video nova-livewall; do
        [ -x "$LEGACY_RF/usr/bin/$b" ] && \
            install -m 0755 "$LEGACY_RF/usr/bin/$b" "$STAGE/usr/bin/$b"
    done
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.media]
exec = "/usr/bin/nova-media"
args = "--state /opt/state --quiet"
restart = "on-failure"
EOF
fi

if [ "$TURNIP" = "1" ]; then
    # Turnip Vulkan ICD (KGSL backend) built by build/build_mesa_turnip_kgsl.sh,
    # plus the dynamic musl loader it needs and a loaderless probe.
    TU_SO=/root/build/mesa/mesa-26.3.2/build-turnip/src/freedreno/vulkan/libvulkan_freedreno.so
    [ -f "$TU_SO" ] || {
        echo "missing $TU_SO - run build/build_mesa_turnip_kgsl.sh" >&2
        exit 1
    }
    if [ ! -f "$STAGE/usr/lib/libc.so" ]; then
        [ -f "$MUSL_DYN/usr/lib/libc.so" ] || {
            echo "missing dynamic musl" >&2
            exit 1
        }
        mkdir -p "$STAGE/lib" "$STAGE/usr/lib"
        install -m 0755 "$MUSL_DYN/usr/lib/libc.so" "$STAGE/usr/lib/libc.so"
        ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    fi
    aarch64-linux-gnu-strip -s -o "$STAGE/usr/lib/libvulkan_freedreno.so" "$TU_SO" \
        || install -m 0755 "$TU_SO" "$STAGE/usr/lib/libvulkan_freedreno.so"
    # Turnip links libdrm for buffer/device queries.
    DRM_SYS=${MESA_SYSROOT:-/root/build/mesa/sysroot}
    DRM_REAL=""
    for f in "$DRM_SYS"/usr/lib/libdrm.so.2.*; do
        if [ -f "$f" ]; then
            install -m 0755 "$f" "$STAGE/usr/lib/$(basename "$f")"
            DRM_REAL=$(basename "$f")
        fi
    done
    if [ -n "$DRM_REAL" ]; then
        ln -sf "$DRM_REAL" "$STAGE/usr/lib/libdrm.so.2"
    fi
    if [ -x "$ROOT/out/native/vk-probe" ]; then
        install -m 0755 "$ROOT/out/native/vk-probe" "$STAGE/usr/bin/vk-probe"
    fi
    if [ -x "$ROOT/tools/qeaf/qeaf-gpu-helper" ]; then
        install -m 0755 "$ROOT/tools/qeaf/qeaf-gpu-helper" \
            "$STAGE/usr/bin/qeaf-gpu-helper"
    fi
fi

if [ "$GPU" = "1" ]; then
    # Vulkan + OpenGL ES userspace for Adreno 612: Turnip KGSL ICD, Khronos
    # Vulkan loader 1.4.363 and Mesa Zink/EGL/GLES2 (all aarch64 musl dynamic).
    [ -f "$MUSL_DYN/usr/lib/libc.so" ] || {
        echo "missing dynamic musl for GPU runtime" >&2
        exit 1
    }
    mkdir -p "$STAGE/lib" "$STAGE/usr/lib" "$STAGE/usr/share/vulkan/icd.d"
    if [ ! -f "$STAGE/usr/lib/libc.so" ]; then
        install -m 0755 "$MUSL_DYN/usr/lib/libc.so" "$STAGE/usr/lib/libc.so"
        ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    fi
    [ -e "$STAGE/lib/ld-musl-aarch64.so.1" ] || \
        ln -sf /usr/lib/libc.so "$STAGE/lib/ld-musl-aarch64.so.1"
    ln -sf libc.so "$STAGE/usr/lib/libc.musl-aarch64.so.1"
    for lib in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so \
               libvulkan.so.1.4.363 libvulkan_freedreno.so libdrm.so.2.134.0; do
        install -m 0755 "$GPU_STAGE/usr/lib/$lib" "$STAGE/usr/lib/$lib"
    done
    ln -sf libEGL.so.1.0.0 "$STAGE/usr/lib/libEGL.so.1"
    ln -sf libGLESv2.so.2.0.0 "$STAGE/usr/lib/libGLESv2.so.2"
    ln -sf libvulkan.so.1.4.363 "$STAGE/usr/lib/libvulkan.so.1"
    ln -sf libdrm.so.2.134.0 "$STAGE/usr/lib/libdrm.so.2"
    install -m 0644 "$GPU_STAGE/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json" \
        "$STAGE/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json"
    for b in vqg_gles_test gles_frame_test kgsl_vk_probe; do
        if [ -x "$GPU_STAGE/usr/bin/$b" ]; then
            install -m 0755 "$GPU_STAGE/usr/bin/$b" "$STAGE/usr/bin/$b"
        fi
    done
fi

# Offline voice stack for Nova AI + keyboard dictation: static whisper-cli /
# nova-kb-voice plus the legacy espeak-ng runtime (LEGACY_DEPENDENCY; copied
# from the legacy rootfs, no apk/package manager). The static STT binaries
# have no libc dependency; the dynamic espeak-ng binary uses the dynamic musl
# staged by NATIVE_MESA/NATIVE_MEDIA plus its private libs/data.
if [ "$GUI" = "1" ]; then
    for b in whisper-cli nova-kb-voice; do
        if [ -x "$LEGACY_RF/usr/bin/$b" ]; then
            install -m 0755 "$LEGACY_RF/usr/bin/$b" "$STAGE/usr/bin/$b"
        else
            echo "warning: $b missing from legacy rootfs" >&2
        fi
    done
    if [ -x "$LEGACY_RF/usr/bin/espeak-ng" ] && \
       [ -f "$LEGACY_RF/usr/lib/libespeak-ng.so.1.52.0" ] && \
       [ -f "$STAGE/usr/lib/libc.so" ]; then
        mkdir -p "$STAGE/usr/lib/nova-voice" "$STAGE/usr/share"
        install -m 0755 "$LEGACY_RF/usr/bin/espeak-ng" \
            "$STAGE/usr/lib/nova-voice/espeak-ng"
        install -m 0755 "$LEGACY_RF/usr/lib/libespeak-ng.so.1.52.0" \
            "$STAGE/usr/lib/nova-voice/libespeak-ng.so.1"
        install -m 0755 "$LEGACY_RF/usr/lib/libpcaudio.so.0.0.1" \
            "$STAGE/usr/lib/nova-voice/libpcaudio.so.0"
        install -m 0755 "$LEGACY_RF/usr/lib/libasound.so.2.0.0" \
            "$STAGE/usr/lib/nova-voice/libasound.so.2"
        install -m 0755 "$LEGACY_RF/usr/lib/libstdc++.so.6.0.34" \
            "$STAGE/usr/lib/nova-voice/libstdc++.so.6"
        install -m 0755 "$LEGACY_RF/usr/lib/libgcc_s.so.1" \
            "$STAGE/usr/lib/nova-voice/libgcc_s.so.1"
        cp -a "$LEGACY_RF/usr/share/espeak-ng-data" "$STAGE/usr/share/"
        if [ ! -e "$STAGE/usr/lib/libc.musl-aarch64.so.1" ]; then
            ln -sf libc.so "$STAGE/usr/lib/libc.musl-aarch64.so.1"
        fi
        cat > "$STAGE/usr/bin/espeak-ng" <<'EOF'
#!/bin/sh
LD_LIBRARY_PATH="/usr/lib/nova-voice${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH
ESPEAK_DATA_PATH="/usr/share"
export ESPEAK_DATA_PATH
exec /usr/lib/nova-voice/espeak-ng "$@"
EOF
        chmod 0755 "$STAGE/usr/bin/espeak-ng"
    else
        echo "warning: legacy espeak-ng runtime or dynamic musl missing; offline TTS disabled" >&2
    fi
fi

if [ -x "$STAGE/usr/bin/nova-jackd" ]; then
    cat >> "$STAGE/etc/nova/init.toml" <<'EOF'

[service.jackd]
exec = "/usr/bin/nova-jackd"
restart = "always"
EOF
fi

# Offline structure checks before packing.
for b in "${BINS[@]}"; do
    bin="$STAGE/usr/bin/$b"
    [ "$b" = "usb-mode" ] && bin="$STAGE/usr/bin/usb-mode.bin"
    file "$bin" | grep -q 'ARM aarch64' || {
        echo "not an aarch64 binary: $b" >&2
        exit 1
    }
    if readelf -l "$bin" 2>/dev/null | grep -q 'interpreter'; then
        if [ "$b" = "novacam" ]; then
            interp=$(readelf -l "$bin" 2>/dev/null | sed -n 's/.*Requesting program interpreter: \(.*\)]/\1/p')
            [ "$interp" = "/lib/ld-musl-aarch64.so.1" ] || {
                echo "novacam interpreter is '$interp' (expected /lib/ld-musl-aarch64.so.1)" >&2
                exit 1
            }
        else
            echo "dynamic interpreter in $b (must be static musl)" >&2
            exit 1
        fi
    fi
done
if [ "$GUI" = "1" ]; then
    for b in "${GUI_BINS[@]}"; do
        file "$STAGE/usr/bin/$b" | grep -q 'ARM aarch64' || {
            echo "not an aarch64 binary: $b" >&2
            exit 1
        }
        if readelf -l "$STAGE/usr/bin/$b" 2>/dev/null | grep -q 'interpreter'; then
            echo "dynamic interpreter in $b (GUI binaries must be static)" >&2
            exit 1
        fi
    done
    if [ -f "$STAGE/usr/bin/llama-server.bin" ]; then
        file "$STAGE/usr/bin/llama-server.bin" | grep -q 'ARM aarch64' || {
            echo "llama-server.bin is not aarch64" >&2
            exit 1
        }
        if readelf -l "$STAGE/usr/bin/llama-server.bin" 2>/dev/null | grep -q 'interpreter'; then
            echo "llama-server.bin is dynamic (must be static)" >&2
            exit 1
        fi
    fi
    for b in whisper-cli nova-kb-voice; do
        bin="$STAGE/usr/bin/$b"
        [ -x "$bin" ] || continue
        file "$bin" | grep -q 'ARM aarch64' || {
            echo "not an aarch64 binary: $b" >&2
            exit 1
        }
        if readelf -l "$bin" 2>/dev/null | grep -q 'interpreter'; then
            echo "dynamic interpreter in $b (offline STT helper must be static)" >&2
            exit 1
        fi
    done
    if [ -x "$STAGE/usr/lib/nova-voice/espeak-ng" ]; then
        file "$STAGE/usr/lib/nova-voice/espeak-ng" | grep -q 'ARM aarch64' || {
            echo "not an aarch64 binary: espeak-ng" >&2
            exit 1
        }
        if [ ! -e "$STAGE/lib/ld-musl-aarch64.so.1" ] && \
           [ ! -L "$STAGE/lib/ld-musl-aarch64.so.1" ]; then
            echo "missing dynamic musl loader for espeak-ng" >&2
            exit 1
        fi
        [ -e "$STAGE/usr/lib/libc.musl-aarch64.so.1" ] || {
            echo "missing libc.musl-aarch64.so.1 for espeak-ng" >&2
            exit 1
        }
        [ -d "$STAGE/usr/share/espeak-ng-data" ] || {
            echo "missing espeak-ng-data" >&2
            exit 1
        }
    fi
fi
if [ "$SSH" = "1" ]; then
    file "$STAGE/usr/sbin/dropbear" | grep -q 'ARM aarch64' || {
        echo "dropbear is not aarch64" >&2
        exit 1
    }
    if readelf -l "$STAGE/usr/sbin/dropbear" 2>/dev/null | grep -q 'interpreter'; then
        echo "dropbear is dynamic (must be static musl)" >&2
        exit 1
    fi
fi
if find "$STAGE" -name '*.apk' | grep -q .; then
    echo "Alpine .apk found in staging" >&2
    exit 1
fi
if grep -rIl 'alpine' "$STAGE" 2>/dev/null | grep -v 'initramfs-manifest' | grep -q .; then
    echo "Alpine string found in staging" >&2
    exit 1
fi

MUSL_LIBC=$(rustc --print target-libdir --target aarch64-unknown-linux-musl)/self-contained/libc.a
{
    echo "# Nova Native initramfs manifest"
    echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "target=aarch64-unknown-linux-musl"
    echo "rustc=$(rustc -V)"
    echo "cargo=$(cargo -V)"
    echo "git=$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "branch=$(git -C "$ROOT" rev-parse --abbrev-ref HEAD 2>/dev/null || echo unknown)"
    echo "alpine_packages=none"
    echo "minirootfs=none"
    echo "apk_tools=none"
    echo "musl_source=Rust target aarch64-unknown-linux-musl self-contained libc"
    if [ -f "$MUSL_LIBC" ]; then
        echo "rust_musl_libc=$MUSL_LIBC"
        echo "rust_musl_libc_sha256=$(sha256sum "$MUSL_LIBC" | cut -d' ' -f1)"
    fi
    echo "binaries:"
    for b in "${BINS[@]}"; do
        bin="$STAGE/usr/bin/$b"
        [ "$b" = "usb-mode" ] && bin="$STAGE/usr/bin/usb-mode.bin"
        echo "  $b sha256=$(sha256sum "$bin" | cut -d' ' -f1) size=$(stat -c %s "$bin")"
    done
    if [ "$GUI" = "1" ]; then
        echo "gui_binaries:"
        for b in "${GUI_BINS[@]}"; do
            echo "  $b sha256=$(sha256sum "$STAGE/usr/bin/$b" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/$b")"
        done
        echo "gui_fonts=Roboto.ttf,MaterialIcons.ttf"
    fi
    if [ -x "$STAGE/usr/bin/whisper-cli" ] || \
       [ -x "$STAGE/usr/bin/nova-kb-voice" ] || \
       [ -x "$STAGE/usr/lib/nova-voice/espeak-ng" ]; then
        echo "offline_voice:"
        for b in whisper-cli nova-kb-voice; do
            [ -x "$STAGE/usr/bin/$b" ] || continue
            echo "  $b sha256=$(sha256sum "$STAGE/usr/bin/$b" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/$b") source=legacy-static"
        done
        if [ -x "$STAGE/usr/lib/nova-voice/espeak-ng" ]; then
            echo "  espeak-ng sha256=$(sha256sum "$STAGE/usr/lib/nova-voice/espeak-ng" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/nova-voice/espeak-ng") legacy_dependency=espeak-ng-1.52.0-r1"
            echo "  libespeak-ng.so.1 sha256=$(sha256sum "$STAGE/usr/lib/nova-voice/libespeak-ng.so.1" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/nova-voice/libespeak-ng.so.1") legacy_dependency=espeak-ng-1.52.0-r1"
            echo "  libpcaudio.so.0 sha256=$(sha256sum "$STAGE/usr/lib/nova-voice/libpcaudio.so.0" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/nova-voice/libpcaudio.so.0") legacy_dependency=pcaudiolib-1.3-r0"
            echo "  libasound.so.2 sha256=$(sha256sum "$STAGE/usr/lib/nova-voice/libasound.so.2" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/nova-voice/libasound.so.2") legacy_dependency=alsa-lib"
            echo "  espeak-ng-data=trimmed vi+en"
        fi
    fi
    if [ -f "$STAGE/usr/bin/llama-server.bin" ]; then
        echo "ai_runtime:"
        echo "  llama-server.bin sha256=$(sha256sum "$STAGE/usr/bin/llama-server.bin" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/llama-server.bin")"
        echo "  llama-server sha256=$(sha256sum "$STAGE/usr/bin/llama-server" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/llama-server")"
        echo "  nova-ai sha256=$(sha256sum "$STAGE/usr/bin/nova-ai" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/nova-ai")"
        echo "  nova-mcp sha256=$(sha256sum "$STAGE/usr/bin/nova-mcp" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/nova-mcp")"
    fi
    if [ "$SSH" = "1" ]; then
        echo "ssh_binaries:"
        echo "  dropbear sha256=$(sha256sum "$STAGE/usr/sbin/dropbear" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/sbin/dropbear")"
        echo "  dropbear_source=upstream DROPBEAR_2026.95 (self-built musl)"
    fi
    if [ "$HW" = "1" ]; then
        echo "hw_binaries:"
        echo "  nova-drives sha256=$(sha256sum "$STAGE/usr/bin/nova-drives" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/nova-drives")"
    fi
    if [ "$MESA" = "1" ]; then
        echo "mesa_libs:"
        for lib in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so; do
            [ -f "$STAGE/usr/lib/$lib" ] && \
                echo "  $lib sha256=$(sha256sum "$STAGE/usr/lib/$lib" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/$lib")"
        done
        echo "  musl_loader sha256=$(sha256sum "$STAGE/usr/lib/libc.so" | cut -d' ' -f1)"
        echo "  musl_source=upstream musl self-built dynamic"
    fi
    if [ "$GPU" = "1" ]; then
        echo "gpu_runtime:"
        for lib in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so \
                   libvulkan.so.1.4.363 libvulkan_freedreno.so libdrm.so.2.134.0; do
            echo "  $lib sha256=$(sha256sum "$STAGE/usr/lib/$lib" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/lib/$lib")"
        done
        echo "  icd_manifest=usr/share/vulkan/icd.d/freedreno_icd.aarch64.json"
        for b in vqg_gles_test gles_frame_test kgsl_vk_probe; do
            [ -x "$STAGE/usr/bin/$b" ] && \
                echo "  $b sha256=$(sha256sum "$STAGE/usr/bin/$b" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/$b")"
        done
        echo "  backend=mesa-zink-egl-gles2 + vulkan-loader-1.4.363 + turnip-kgsl"
        echo "  cpu_fallback=default (VQG_BACKEND=cpu); set VQG_BACKEND=gles to enable"
    fi
    echo "overlay_firmware:"
    while IFS= read -r f; do
        [ -n "$f" ] || continue
        rel=${f#"$STAGE"/}
        echo "  $rel sha256=$(sha256sum "$f" | cut -d' ' -f1) size=$(stat -c %s "$f") source=rootfs-overlay/$rel"
    done < <(find "$STAGE/lib/firmware" -type f | sort)
    echo "runtime_firmware_source=official read-only modem and bluetooth partitions on device; mounted by nova-init"
} > "$STAGE/usr/share/nova/initramfs-manifest.txt"

mkdir -p "$(dirname "$OUT")"
cd "$STAGE"
find . -print0 | cpio --null -o -H newc 2>/dev/null \
    | xz --format=lzma -9 -c > "$OUT"
sync
if ! xz --format=lzma -t "$OUT" 2>/dev/null; then
    echo "warning: initramfs failed xz -t; repacking" >&2
    find . -print0 | cpio --null -o -H newc 2>/dev/null \
        | xz --format=lzma -9 -c > "$OUT.repack"
    xz --format=lzma -t "$OUT.repack"
    mv -f "$OUT.repack" "$OUT"
fi
cp "$STAGE/usr/share/nova/initramfs-manifest.txt" "$MANIFEST_OUT"
{
    echo "initramfs=$OUT"
    echo "sha256=$(sha256sum "$OUT" | cut -d' ' -f1)"
    echo "size=$(stat -c %s "$OUT")"
} | tee "$OUT.sha256"
ls -la "$OUT"
