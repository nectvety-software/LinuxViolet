#!/bin/sh
# Read-only network audit: interfaces, addresses, Wi-Fi association, rfkill.
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "interfaces"
run ip -o link
run ip -o addr
run ip route

section "wlan"
rd /sys/class/net/wlan0/operstate wlan0.state
rd /sys/class/net/wlan0/address wlan0.mac
if have wpa_cli; then
    wpa_cli -i wlan0 status 2>&1 | head -n 12 || true
else
    say '(wpa_cli missing)'
fi
[ -r /tmp/wifi-up.log ] && { say '-- /tmp/wifi-up.log (tail)'; tail -n 15 /tmp/wifi-up.log; }

section "rfkill"
run rfkill list

section "bluetooth"
ls /sys/class/bluetooth 2>/dev/null || say '(no hci device)'
if have bluetoothctl; then bluetoothctl show 2>&1 | head -n 8 || true; fi

section "modem / qrtr"
ls /dev/subsys_modem /dev/smdcntl8 /dev/smd7 /dev/smd8 2>/dev/null || true
have qrtr-lookup && qrtr-lookup 2>&1 | head -n 20 || say '(qrtr-lookup missing)'

section "dmesg (network)"
dmesg_grep 'wlan|icnss|wlfw|wcss|ipa|rmnet|modem|qrtr|btqca|hci'

say ''
say 'AUDIT_NETWORK_DONE'
