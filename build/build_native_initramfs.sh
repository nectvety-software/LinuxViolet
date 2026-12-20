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
SSH_DIR=$ROOT/out/native/ssh
DRV_DIR=$ROOT/out/native/drivers
LEGACY_RF=${NATIVE_LEGACY_ROOTFS:-/root/build/rootfs}
OUT=${NATIVE_INITRAMFS_OUT:-$ROOT/out/native/initramfs-nova-native$([ "$GUI" = 1 ] && echo -gui).cpio.lzma}
MANIFEST_OUT=$OUT.manifest.txt
BINS=(nova-init nova-serviced nova-service-cli nova-console nova-ui nova-netd nova-wifid nova-hwd nova-aplay nova-bt nova-sh-utils wifi-join nova-klog nova-watchdog nova-app nova-pkg nova-recovery)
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
command -v cpio >/dev/null || { echo "missing cpio" >&2; exit 1; }
command -v xz >/dev/null || { echo "missing xz" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE"/proc "$STAGE"/sys "$STAGE"/dev "$STAGE"/tmp "$STAGE"/run \
         "$STAGE"/etc/nova/services "$STAGE"/etc/nova/nvpkg-keys \
         "$STAGE"/usr/bin "$STAGE"/usr/share/nova "$STAGE"/opt "$STAGE"/var/log \
         "$STAGE"/lib/firmware "$STAGE"/modem "$STAGE"/btfw
chmod 1777 "$STAGE/tmp"

for b in "${BINS[@]}"; do
    install -m 0755 "$BINDIR/$b" "$STAGE/usr/bin/$b"
done
# App run.sh scripts use dirname/basename; provide them without BusyBox.
if [ -x "$STAGE/usr/bin/nova-sh-utils" ]; then
    ln -sf nova-sh-utils "$STAGE/usr/bin/dirname"
    ln -sf nova-sh-utils "$STAGE/usr/bin/basename"
fi

# Speaker amplifier calibration firmware (TAS2563). The kernel driver asks for
# it at probe; without it the amp stays silent (seen as a firmware timeout).
mkdir -p "$STAGE/lib/firmware"
for fw in tas2563_uCDSP.bin; do
    if [ -f "$ROOT/rootfs-overlay/lib/firmware/$fw" ]; then
        cp "$ROOT/rootfs-overlay/lib/firmware/$fw" "$STAGE/lib/firmware/$fw"
    fi
done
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
restart = "on-failure"

[service.console]
exec = "/usr/bin/nova-console"
args = "/dev/ttyGS0"
after = "serviced"
restart = "on-failure"

[service.klog]
exec = "/usr/bin/nova-klog"
after = "serviced"
restart = "always"

[service.watchdog]
exec = "/usr/bin/nova-watchdog"
after = "serviced"
restart = "on-failure"
EOF
if [ "$GUI" = "1" ]; then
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
    # Static system apps from the same source tree, so their tiles open on the
    # native system too. Dynamic ones are skipped (they would need Alpine libs).
    SYSTEM_APPS=(nova-files nova-gallery nova-music nova-camera nova-browser-c
                 nova-wallpaper nova-calendar nova-weather nova-iot nova-ai
                 nova-mcp nova-media nova-music-player nova-hw camctl mediactl)
    for b in "${SYSTEM_APPS[@]}"; do
        f="$LEGACY_RF/usr/bin/$b"
        [ -x "$f" ] || continue
        if readelf -l "$f" 2>/dev/null | grep -q 'interpreter'; then
            echo "skip dynamic app: $b" >&2
            continue
        fi
        install -m 0755 "$f" "$STAGE/usr/bin/$b"
    done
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
    printf 'STORE_BASE=http://192.168.42.2:8000/apps\n' > "$STAGE/etc/nova-ui.conf"
    # No userdata mount in this test image: the shell would otherwise run the
    # first-boot wizard. A real image mounts /opt and uses the user's state.
    touch "$STAGE/opt/state/oobe_done"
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

# Offline structure checks before packing.
for b in "${BINS[@]}"; do
    file "$STAGE/usr/bin/$b" | grep -q 'ARM aarch64' || {
        echo "not an aarch64 binary: $b" >&2
        exit 1
    }
    if readelf -l "$STAGE/usr/bin/$b" 2>/dev/null | grep -q 'interpreter'; then
        echo "dynamic interpreter in $b (must be static musl)" >&2
        exit 1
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
        echo "  $b sha256=$(sha256sum "$STAGE/usr/bin/$b" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/$b")"
    done
    if [ "$GUI" = "1" ]; then
        echo "gui_binaries:"
        for b in "${GUI_BINS[@]}"; do
            echo "  $b sha256=$(sha256sum "$STAGE/usr/bin/$b" | cut -d' ' -f1) size=$(stat -c %s "$STAGE/usr/bin/$b")"
        done
        echo "gui_fonts=Roboto.ttf,MaterialIcons.ttf"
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
