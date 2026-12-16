#!/bin/sh
# Read-only power audit: battery/charger, thermal, cpufreq, suspend state.
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "power supplies"
for p in /sys/class/power_supply/*; do
    [ -d "$p" ] || continue
    say "-- $(basename "$p")"
    for f in capacity status voltage_now current_now temp health charge_type online; do
        rd "$p/$f" "$f"
    done
done

section "thermal"
for z in /sys/class/thermal/thermal_zone*; do
    [ -e "$z/type" ] && printf '%s=%s\n' "$(cat "$z/type")" "$(cat "$z/temp" 2>/dev/null)"
done

section "cpufreq"
for p in /sys/devices/system/cpu/cpufreq/policy*; do
    [ -d "$p" ] || continue
    rd "$p/scaling_governor" "$(basename "$p").governor"
    rd "$p/scaling_cur_freq" "$(basename "$p").cur_freq"
done

section "suspend"
for f in /sys/power/state /sys/power/suspend_stats/success \
         /sys/power/suspend_stats/fail /sys/power/wakeup_count \
         /opt/state/deepsleep; do
    rd "$f"
done
rd /proc/uptime uptime
rd /proc/loadavg loadavg

section "dmesg (power)"
dmesg_grep 'battery|charger|qpnp|power|suspend|resume|thermal|dwc3'

say ''
say 'AUDIT_POWER_DONE'
