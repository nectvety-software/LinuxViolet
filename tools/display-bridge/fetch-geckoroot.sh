#!/bin/sh
# Dựng lại /opt/geckoroot trên máy (chạy TRÊN THIẾT BỊ, cần /sbin/apk của
# rootfs Alpine 3.25 + mạng Wi-Fi). Dùng /opt/apkcache làm cache .apk.
# Cách dùng:  sh fetch-geckoroot.sh [thư_mục_gốc]   (mặc định /opt/geckoroot)
# Sau khi xong: áp patch modesetting (xem docs/gecko-phase0-report.md §4) hoặc
# chép modesetting_drv.so đã vá vào usr/lib/xorg/modules/drivers/.
set -e
ROOT=${1:-/opt/geckoroot}
CACHE=/opt/apkcache
REPO_MAIN=https://dl-cdn.alpinelinux.org/alpine/v3.25/main
REPO_COMM=https://dl-cdn.alpinelinux.org/alpine/v3.25/community
mkdir -p "$CACHE" "$ROOT/etc/apk"
# Thứ tự gói: base -> display bridge -> Firefox ESR -> font tiếng Việt -> công cụ build/debug
/sbin/apk --root "$ROOT" --initdb --arch aarch64 --cache-dir "$CACHE" \
    --repository "$REPO_MAIN" --repository "$REPO_COMM" \
    add busybox musl alpine-baselayout ca-certificates-bundle \
        xorg-server xorg-server-common xf86-video-fbdev xf86-input-evdev \
        xf86-input-libinput xkeyboard-config xauth xrandr xwd xdotool \
        gtk+3.0 fontconfig freetype harfbuzz \
        font-noto font-dejavu \
        firefox-esr \
        bash coreutils sed grep \
        clang23 meson ninja gdb weston bubblewrap file
echo "Xong: $ROOT — kiểm tra: chroot $ROOT /usr/bin/firefox-esr --version"
