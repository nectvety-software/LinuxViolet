#!/bin/sh
# Read-only sensor audit: IIO devices/attributes, input devices, SSC state.
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "iio devices"
for d in /sys/bus/iio/devices/iio:device*; do
    [ -d "$d" ] || continue
    printf '%s name=%s\n' "$(basename "$d")" "$(cat "$d/name" 2>/dev/null)"
    ls "$d" 2>/dev/null | grep -E 'in_.*_(raw|scale|input)' | head -n 8
done

section "input devices"
run grep -E 'N: Name|H: Handlers' /proc/bus/input/devices

section "sensor core (SSC/SLPI)"
ls /dev/subsys_* 2>/dev/null | grep -E 'slpi|adsp|cdsp' || true
ls /sys/class/sensors 2>/dev/null || say '(no /sys/class/sensors)'
for d in /sys/bus/msm_subsys/devices/subsys*; do
    [ -e "$d/name" ] && printf '%s=%s\n' "$(cat "$d/name")" "$(cat "$d/state" 2>/dev/null)"
done

section "dmesg (sensors)"
dmesg_grep 'ssc|sensor|iio|slimbus|slpi|lsm6|stk3|ak[0-9]'

say ''
say 'AUDIT_SENSORS_DONE'
