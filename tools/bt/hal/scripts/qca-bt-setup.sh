#!/bin/sh
# Prepare the WCN3990 Bluetooth stack: firmware check, stable MAC, rfkill.
# Called by udev (99-qca-wcn3990-bt.rules) or from init on NovaLinux.
set -u
LOG=/tmp/qca-bt.log
MACFILE=/opt/state/bt_mac
FW=/lib/firmware/qca

mkdir -p "$FW" /opt/state 2>/dev/null

# Stable MAC derived from the SoC serial, generated once.
if [ ! -f "$MACFILE" ]; then
    SER=$(cat /sys/class/socinfo/soc_serial_num 2>/dev/null)
    [ -n "$SER" ] || SER=$(tr -d '\0' < /proc/device-tree/serial-number 2>/dev/null)
    [ -n "$SER" ] || SER="violet"
    H=$(printf '%s' "$SER" | cksum | cut -d' ' -f1)
    A=$((H % 256)); B=$((H / 256 % 256)); C=$((H / 65536 % 256))
    printf '02:%02X:%02X:%02X:39:90\n' "$A" "$B" "$C" > "$MACFILE"
fi
MAC=$(cat "$MACFILE" 2>/dev/null)

for f in crbtfw21.tlv crnv21.bin; do
    [ -e "$FW/$f" ] || echo "$(date) missing firmware $FW/$f" >> "$LOG"
done

# Unblock the radio (soft kill), keep the hard-kill state visible in the log.
for r in /sys/class/rfkill/rfkill*; do
    [ "$(cat "$r/type" 2>/dev/null)" = "bluetooth" ] || continue
    echo 0 > "$r/soft" 2>/dev/null
    echo "$(date) $r soft=0 hard=$(cat "$r/hard" 2>/dev/null)" >> "$LOG"
done

# Apply the MAC while the controller is down (needs BlueZ btmgmt).
if command -v btmgmt >/dev/null 2>&1 && [ -n "$MAC" ]; then
    btmgmt power off >/dev/null 2>&1
    btmgmt public-addr "$MAC" >/dev/null 2>&1 && \
        echo "$(date) public-addr $MAC" >> "$LOG"
fi
