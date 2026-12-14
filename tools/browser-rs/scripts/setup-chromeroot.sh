#!/bin/sh
# Create the Chromium chroot used by nova-browser on the device.
# Run on the device (Alpine, aarch64) with network access:
#   ssh root@192.168.42.1 'sh -s' < scripts/setup-chromeroot.sh
set -e
R=${CHROMEROOT:-/opt/chromeroot}

mkdir -p "$R/etc" "$R/proc" "$R/sys" "$R/dev/shm" "$R/tmp" "$R/root/nova-profile"
[ -d "$R/etc/apk" ] || cp -a /etc/apk "$R/etc/"
chmod 1777 "$R/tmp" "$R/dev/shm"

apk --root "$R" --initdb --arch aarch64 \
    --repository https://cdn.alpinelinux.org/v3.25/main \
    --repository https://cdn.alpinelinux.org/v3.25/community \
    add chromium font-noto font-dejavu tzdata

# Chromium resolves DNS through /etc/resolv.conf; keep a copy in the chroot.
[ -r /etc/resolv.conf ] && cp /etc/resolv.conf "$R/etc/resolv.conf"

# Smoke test: mount the pseudo filesystems the engine mounts at runtime.
mountpoint -q "$R/proc" || mount -t proc proc "$R/proc"
mountpoint -q "$R/dev" || mount --bind /dev "$R/dev"
chroot "$R" /usr/bin/chromium --version
echo "chromeroot ready: $R"
du -sh "$R"
