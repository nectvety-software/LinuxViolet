#!/bin/sh
# Deploy ONLY the X11 clipboard bridge; leave the running phone/UI binaries
# and all other OS components untouched.
# Run from the LinuxViolet repository root (Git Bash):
#   PHONE_HOST=192.168.42.1 sh tools/display-bridge/phone/deploy-clipboardd.sh
set -e
PHONE_HOST=${PHONE_HOST:-192.168.42.1}
export PHONE_HOST
BASE=/opt/state/novabrowser-gecko
ROOT=/opt/geckoroot
remote() { python tools/ssh-exec.py run "$1"; }
put() { python tools/ssh-exec.py put "$1" "$2"; }

remote "mkdir -p $BASE/os"
put "tools/display-bridge/phone/nova-clipboardd.c" "$BASE/os/nova-clipboardd.c"
put "tools/ui-kit/nova-clipboard.c" "$BASE/os/nova-clipboard.c"
put "tools/ui-kit/nova-clipboard.h" "$BASE/os/nova-clipboard.h"
remote "chroot $ROOT /usr/bin/clang -O2 -Wall -I$BASE/os -o $BASE/nova-clipboardd $BASE/os/nova-clipboardd.c $BASE/os/nova-clipboard.c -lX11 -lXfixes && chmod 0755 $BASE/nova-clipboardd && file $BASE/nova-clipboardd"
echo "CLIPBOARDD_DEPLOY_OK"
