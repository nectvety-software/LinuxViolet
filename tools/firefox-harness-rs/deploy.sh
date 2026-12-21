#!/bin/sh
# Cài harness Firefox bản native (không Alpine) lên thiết bị.
#
# Vì sao cần: OS Nova Native Userspace không có /bin/sh, BusyBox, mount, chroot,
# ps, date... trên host nên /opt/apps/org.mozilla.firefox/run.sh (shell script)
# và harness.sh không chạy được. nova-firefox là ELF tĩnh aarch64-musl làm đúng
# các việc đó bằng syscall (mount/umount2/chroot/fork/exec) và vẫn chạy
# Gecko/Xorg/UI trong rootfs runtime /opt/geckoroot.
#
# Cài đặt (trên userdata /opt — dùng chung giữa OS Alpine cũ và OS native):
#   $BASE/nova-firefox                         ELF tĩnh (755)
#   /opt/apps/org.mozilla.firefox/app.conf     EXEC=$BASE/nova-firefox (đường dẫn tuyệt đối)
# nova-shell đọc app.conf rồi execl() thẳng ELF, không cần /bin/sh.
#
# Chạy trên PC (Git Bash) từ gốc repo LinuxViolet (cần SSH tới thiết bị):
#   export MSYS_NO_PATHCONV=1
#   PHONE_HOST=192.168.42.1 sh tools/firefox-harness-rs/deploy.sh
#
# Tự nhận chế độ:
#   - OS đầy đủ (/opt/apps tồn tại): ghi thẳng vào /opt.
#   - NovaLinux Recovery (initramfs, /opt rỗng trên tmpfs): mount userdata
#     /dev/mmcblk0p87 tại /mnt/u, ghi vào root của nó (root p87 chính là /opt),
#     sync rồi umount.
set -e
PHONE_HOST=${PHONE_HOST:-192.168.42.1}
export PHONE_HOST
BIN=tools/firefox-harness-rs/target/aarch64-unknown-linux-musl/release/nova-firefox

remote() { python tools/ssh-exec.py run "$1"; }
put() { python tools/ssh-exec.py put "$1" "$2"; }

sh tools/firefox-harness-rs/build.sh

MODE=$(python tools/ssh-exec.py run 'if [ -d /opt/apps ]; then echo REAL; else echo RECOVERY; fi' | tr -d '\r' | tail -n 1)
case "$MODE" in
REAL)
    BASE=/opt/state/novabrowser-gecko
    APP=/opt/apps/org.mozilla.firefox
    ;;
RECOVERY)
    BASE=/mnt/u/state/novabrowser-gecko
    APP=/mnt/u/apps/org.mozilla.firefox
    remote "mkdir -p /mnt/u && mount -t ext4 -o rw /dev/mmcblk0p87 /mnt/u && test -d /mnt/u/apps"
    ;;
*)
    echo "deploy: không xác định được chế độ thiết bị: $MODE" >&2
    exit 1
    ;;
esac
echo "deploy: MODE=$MODE BASE=$BASE APP=$APP"

remote "mkdir -p $BASE"
put "$BIN" "$BASE/nova-firefox"
remote "chmod 755 $BASE/nova-firefox && ls -l $BASE/nova-firefox && sha256sum $BASE/nova-firefox"

# Trỏ app thẳng tới ELF tuyệt đối; giữ nguyên NAME/ICON/VERSION và run.sh cũ
# (run.sh vẫn dùng được trên ảnh Alpine legacy nếu cần quay lại).
remote "printf 'NAME=Firefox\nEXEC=/opt/state/novabrowser-gecko/nova-firefox\nICON=F\nVERSION=0.0.1\n' > $APP/app.conf && cat $APP/app.conf"
remote "ls -l $APP"

if [ "$MODE" = RECOVERY ]; then
    remote "sync && umount /mnt/u && echo UNMOUNTED"
fi
