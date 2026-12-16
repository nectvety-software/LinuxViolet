#!/bin/sh
# Read-only camera audit: V4L2 nodes, subdev names, flash LEDs, ISP topology.
# It never starts a camera stream (capture can hang this kernel).
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "video nodes"
ls /dev/video* /dev/v4l-subdev* 2>/dev/null || say '(none)'
for v in /sys/class/video4linux/*; do
    [ -e "$v/name" ] && printf '%s: %s\n' "$(basename "$v")" "$(cat "$v/name")"
done

section "media topology (if media-ctl exists)"
if have media-ctl; then
    for d in /dev/media*; do [ -e "$d" ] && { say "-- $d"; media-ctl -d "$d" -p 2>&1 | head -n 30; }; done
else
    say '(media-ctl missing)'
fi

section "flash / torch"
ls /sys/class/leds 2>/dev/null | grep -E 'flash|torch' || say '(none)'

section "camctl (read-only commands)"
if [ -x /usr/bin/camctl ]; then
    camctl nodes 2>&1 | head -n 40 || true
    camctl caps 2>&1 | head -n 20 || true
else
    say '(camctl missing)'
fi

section "dmesg (camera)"
dmesg_grep 'cam_|cam-|cci|csid|vfe|isp|imx|ov[0-9]|s5k|eeprom|actuator'

say ''
say 'AUDIT_CAMERA_DONE'
