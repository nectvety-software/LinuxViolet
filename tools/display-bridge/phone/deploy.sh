#!/bin/sh
# Đẩy mã nguồn thành phần OS + UI phone lên điện thoại, build trong chroot
# geckoroot và cài đặt. Chạy trên PC (Git Bash) từ gốc repo LinuxViolet:
#   export MSYS_NO_PATHCONV=1 PHONE_HOST=192.168.0.7
#   sh tools/display-bridge/phone/deploy.sh
set -e
PHONE_HOST=${PHONE_HOST:-192.168.0.7}
export PHONE_HOST
BASE=/opt/state/novabrowser-gecko
ROOT=/opt/geckoroot
UI=tools/ui-kit
PH=tools/display-bridge/phone

remote() { python tools/ssh-exec.py run "$1"; }
put() { python tools/ssh-exec.py put "$1" "$2"; }

remote "mkdir -p $BASE/os/vendor $BASE/profile/chrome $ROOT/usr/share/fonts"

for f in nova-ui.h nova-volume.h nova-volume-hud.h nova-volume.c nova-kb.h nova-kb.c nova-kb-voice.h \
         nova-clipboard.h nova-clipboard.c nova-status.h nova-status.c \
         nova-home-indicator.h nova-home-indicator.c nova-gesture.h \
         nova-gesture.c nova-scroll.h nova-scroll.c; do
    put "$UI/$f" "$BASE/os/$f"
done
put "tools/vqg/engine/vendor/stb_truetype.h" "$BASE/os/vendor/stb_truetype.h"

for f in nova_ui_x11.h nova_ui_x11.c nova_phone.c nova_touch.c nova-clipboardd.c build.sh; do
    put "$PH/$f" "$BASE/os/$f"
done
put "out/native/release/volume-set" "$BASE/volume-set"
put "tools/display-bridge/xorg/harness.sh" "$BASE/harness.sh"
# Hồ sơ Firefox chế độ điện thoại: prefs (Marionette 2828, UA Mobile...) +
# userChrome.css ẩn toàn bộ chrome (UI Firefox Rust vẽ giao diện thay thế).
put "$PH/user.js" "$BASE/profile/user.js"
put "$PH/userChrome.css" "$BASE/profile/chrome/userChrome.css"
put "$PH/userContent.css" "$BASE/profile/chrome/userContent.css"

# Font Roboto + Material Icons của OS -> chroot để shim vẽ chữ/icon giống OS.
remote "cp /usr/share/fonts/Roboto.ttf $ROOT/usr/share/fonts/Roboto.ttf && cp /usr/share/fonts/MaterialIcons.ttf $ROOT/usr/share/fonts/MaterialIcons.ttf && ls -l $ROOT/usr/share/fonts/Roboto.ttf $ROOT/usr/share/fonts/MaterialIcons.ttf"

# Bỏ bàn phím matchbox + layout tự vẽ cũ.
remote "rm -f $BASE/keyboard.xml $BASE/nova-gesture $BASE/nova_gesture.c $BASE/nova_touch.c $BASE/osk.log $BASE/phone.err; rm -rf $BASE/.matchbox"

remote "chmod +x $BASE/harness.sh $BASE/os/build.sh && chroot $ROOT /bin/sh $BASE/os/build.sh && ls -l $BASE/nova-phone $BASE/nova-touch"

# UI Firefox viết bằng Rust (tools/firefox-rs) -> $BASE/firefox-ui.
sh tools/firefox-rs/build.sh

# Launcher Firefox không Alpine (ELF tĩnh Rust) -> $BASE/nova-firefox và
# app.conf EXEC trỏ tuyệt đối (chạy được trên cả ảnh Alpine cũ lẫn OS Nova Native).
sh tools/firefox-harness-rs/deploy.sh
