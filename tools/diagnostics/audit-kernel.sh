#!/bin/sh
# Read-only kernel audit: version, cmdline, config, modules, CPU.
# Usage: sh audit-kernel.sh [--no-dmesg]
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "kernel"
run uname -a
rd /proc/cmdline cmdline

section "cpu"
run nproc
have grep && grep -m 2 -E 'processor|Features|BogoMIPS' /proc/cpuinfo 2>/dev/null || true
for p in /sys/devices/system/cpu/cpufreq/policy*; do
    [ -d "$p" ] || continue
    rd "$p/scaling_governor" "$(basename "$p").governor"
    rd "$p/scaling_cur_freq" "$(basename "$p").cur_freq"
    rd "$p/scaling_max_freq" "$(basename "$p").max_freq"
done
rd /sys/devices/system/cpu/online cpu.online

section "config (if exposed)"
if [ -r /proc/config.gz ] && have zcat; then
    zcat /proc/config.gz | grep -E 'VIOLET|MACH_XIAOMI|NOVA|WLAN|BT_QCA|SPECTRA|TAS2563|SENSORS_SSC|GNSS|NFC' || true
elif [ -r /boot/config ]; then
    grep -E 'VIOLET|MACH_XIAOMI|NOVA|WLAN|BT_QCA|SPECTRA|TAS2563|SENSORS_SSC|GNSS|NFC' /boot/config || true
else
    say '(kernel config not exposed at runtime; repo fragment only)'
fi

section "modules"
if [ -r /proc/modules ]; then
    if [ -s /proc/modules ]; then head -n 20 /proc/modules; else say '(none loaded)'; fi
fi

section "subsystems"
ls /dev/subsys_* 2>/dev/null || say '(no /dev/subsys_*)'
for d in /sys/bus/msm_subsys/devices/*; do
    [ -e "$d/name" ] && printf '%s=%s\n' "$(cat "$d/name")" "$(cat "$d/state" 2>/dev/null)"
done

if [ "$1" != "--no-dmesg" ]; then
    section "dmesg (key lines; ring buffer may have rotated)"
    dmesg_grep 'wcn|icnss|wlan|btqca|hci|wcd|tas|adsp|lpass|cam_|cam-|nvt|fpc|goodix|kgsl|adreno|mdss|dsi|modem|qmi|qrtr|sensor|iio|ipa'
fi

say ''
say 'AUDIT_KERNEL_DONE'
