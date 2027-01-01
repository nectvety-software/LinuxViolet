#!/bin/sh
# Build nova-phone + nova-touch từ mã nguồn thành phần OS + shim X11.
# Chạy TRONG chroot geckoroot:
#   chroot /opt/geckoroot /bin/sh /opt/state/novabrowser-gecko/os/build.sh
set -e
OS=/opt/state/novabrowser-gecko/os
OUT=/opt/state/novabrowser-gecko
CC=${CC:-/usr/bin/clang}
CFLAGS="-O2 -Wall -I$OS"
$CC $CFLAGS -o "$OUT/nova-phone" \
    "$OS/nova_phone.c" "$OS/nova_ui_x11.c" "$OS/nova-volume.c" "$OS/nova-kb.c" \
    "$OS/nova-clipboard.c" "$OS/nova-status.c" "$OS/nova-home-indicator.c" \
    -lX11 /usr/lib/libXtst.so.6 -lm
$CC $CFLAGS -o "$OUT/nova-touch" \
    "$OS/nova_touch.c" "$OS/nova-gesture.c" "$OS/nova-home-indicator.c" \
    "$OS/nova-scroll.c" "$OS/nova-volume.c" \
    -lX11 /usr/lib/libXtst.so.6 -lXfixes -lm
# Bridge Gecko/GTK's X11 CLIPBOARD selection to the persistent OS store.
$CC $CFLAGS -o "$OUT/nova-clipboardd" \
    "$OS/nova-clipboardd.c" "$OS/nova-clipboard.c" -lX11 -lXfixes
chmod 0755 "$OUT/nova-clipboardd"
echo BUILD_OK
