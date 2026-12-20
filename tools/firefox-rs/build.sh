#!/bin/sh
# Build UI Firefox (Rust) cho điện thoại:
#   cargo build --release --target aarch64-unknown-linux-musl (staticlib firefox_ui)
#   -> đẩy .a + cầu C (native/main.c, native/ffx.c) lên thiết bị
#   -> clang trong chroot geckoroot biên dịch cầu C và liên kết với thành phần
#      OS (nova_ui_x11.c, nova-kb.c, nova-clipboard.c, nova-status.c,
#      nova-home-indicator.c) -> $BASE/firefox-ui.
# Chạy trên PC (Git Bash) từ gốc repo LinuxViolet:
#   export MSYS_NO_PATHCONV=1 PHONE_HOST=192.168.0.7
#   sh tools/firefox-rs/build.sh
set -e
PHONE_HOST=${PHONE_HOST:-192.168.0.7}
export PHONE_HOST
BASE=/opt/state/novabrowser-gecko
ROOT=/opt/geckoroot
HERE=tools/firefox-rs
PATH="/c/Users/doxuanhop/.cargo/bin:$PATH"
export PATH

cargo build --release --target aarch64-unknown-linux-musl --manifest-path "$HERE/Cargo.toml"

remote() { python tools/ssh-exec.py run "$1"; }
put() { python tools/ssh-exec.py put "$1" "$2"; }

remote "mkdir -p $BASE/rust"
put "$HERE/target/aarch64-unknown-linux-musl/release/libfirefox_ui.a" "$BASE/rust/libfirefox_ui.a"
put "$HERE/native/main.c" "$BASE/rust/main.c"
put "$HERE/native/ffx.c" "$BASE/rust/ffx.c"

remote "chroot $ROOT /bin/sh -c 'set -e; OS=$BASE/os; R=$BASE/rust; C=/usr/bin/clang; \$C -O2 -Wall -I\$OS -I\$OS/vendor -c \$R/ffx.c -o \$R/ffx.o; \$C -O2 -Wall -c \$R/main.c -o \$R/main.o; \$C -O2 -I\$OS -I\$OS/vendor -o $BASE/firefox-ui \$R/main.o \$R/ffx.o \$OS/nova_ui_x11.c \$OS/nova-kb.c \$OS/nova-clipboard.c \$OS/nova-status.c \$OS/nova-home-indicator.c \$R/libfirefox_ui.a -lX11 /usr/lib/libXtst.so.6 -lXfixes -lm' && ls -l $BASE/firefox-ui"
