#!/bin/bash
# Build the Alpine-free Nova Native initramfs from Rust artifacts.
#
# No Alpine minirootfs, no apk, no Alpine repository: the only libc is the
# musl that ships with the Rust aarch64-unknown-linux-musl target, and every
# userspace binary is built by build/build_native_userspace.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${NATIVE_PROFILE:-release}
BINDIR=$ROOT/out/native/$PROFILE
STAGE=${NATIVE_STAGE:-/tmp/nova-native-rootfs}
OUT=${NATIVE_INITRAMFS_OUT:-$ROOT/out/native/initramfs-nova-native.cpio.lzma}
MANIFEST_OUT=$OUT.manifest.txt
BINS=(nova-init nova-serviced nova-service-cli nova-console nova-ui nova-pkg nova-recovery)

for b in "${BINS[@]}"; do
    [ -x "$BINDIR/$b" ] || {
        echo "missing $BINDIR/$b - run build/build_native_userspace.sh first" >&2
        exit 1
    }
done
command -v cpio >/dev/null || { echo "missing cpio" >&2; exit 1; }
command -v xz >/dev/null || { echo "missing xz" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE"/proc "$STAGE"/sys "$STAGE"/dev "$STAGE"/tmp "$STAGE"/run \
         "$STAGE"/etc/nova/services "$STAGE"/etc/nova/nvpkg-keys \
         "$STAGE"/usr/bin "$STAGE"/usr/share/nova "$STAGE"/opt "$STAGE"/var/log
chmod 1777 "$STAGE/tmp"

for b in "${BINS[@]}"; do
    install -m 0755 "$BINDIR/$b" "$STAGE/usr/bin/$b"
done
# The kernel execs /init before anything else.
install -m 0755 "$BINDIR/nova-init" "$STAGE/init"

cat > "$STAGE/etc/nova/init.toml" <<'EOF'
# Nova Native initramfs (phase F). No Alpine components.
[init]
log = "/var/log/nova-init.log"
hostname = "violet-linux"
mount = true
shutdown_timeout_ms = 3000
recovery = ""
splash = true
usb_console = true

[service.serviced]
exec = "/usr/bin/nova-serviced"
args = "--config /etc/nova/services --socket /run/nova/service.sock --log /run/nova-serviced.log"
restart = "always"
critical = false

[service.console]
exec = "/usr/bin/nova-console"
args = "/dev/ttyGS0"
after = "serviced"
restart = "on-failure"

[service.ui]
exec = "/usr/bin/nova-ui"
after = "serviced"
restart = "always"
EOF

# The kernel runs /init with no arguments: this marker is the initramfs'
# explicit opt-in to PID 1 mode (a dev namespace still needs --allow-pid1).
touch "$STAGE/etc/nova/allow-pid1"

# Device nodes the kernel/init need before devtmpfs exists.
mknod -m 600 "$STAGE/dev/console" c 5 1
mknod -m 666 "$STAGE/dev/null" c 1 3
mknod -m 666 "$STAGE/dev/zero" c 1 5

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
