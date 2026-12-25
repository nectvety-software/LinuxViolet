#!/bin/bash
# Flashes a built kernel QEAF boot image to the phone's boot partition via the
# running NovaLinux (nova-flash over SSH), then reboots.
#
#   bash kernel-qeaf/flash.sh out/boot-qeaf0.img
#
# Keep out/boot-safe.img handy: a kernel that never returns drops the phone off
# the SSH link, and the way back is the hardware recovery key combo or EDL.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
IMG=${1:-$ROOT/out/boot-qeaf0.img}
[ -f "$IMG" ] || { echo "missing $IMG" >&2; exit 1; }
HOST=${PHONE_HOST:-192.168.0.7}
for f in "$IMG" "$ROOT/out/nova-flash-dyn"; do
    [ -f "$f" ] || { echo "missing $f" >&2; exit 1; }
done

cd "$ROOT"
PHONE_HOST=$HOST python3 tools/ssh-exec.py put out/nova-flash-dyn /opt/state/nf
PHONE_HOST=$HOST python3 tools/ssh-exec.py put "$IMG" /opt/state/boot-qeaf0.img
PHONE_HOST=$HOST python3 tools/ssh-exec.py run \
    "/lib/ld-musl-aarch64.so.1 /opt/state/nf /opt/state/boot-qeaf0.img boot --yes"
PHONE_HOST=$HOST python3 tools/ssh-exec.py run \
    "echo s > /proc/sysrq-trigger; echo b > /proc/sysrq-trigger" || true
echo "flashed $IMG; phone is rebooting into kernel QEAF"
