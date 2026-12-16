#!/bin/sh
# Read-only firmware inventory: presence and SHA-256 of the blobs the OS uses.
# It never copies, replaces or writes firmware.
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "firmware mounts"
have mount && mount 2>/dev/null | grep -E 'modem|btfw|firmware' || true

section "firmware directories"
for d in /lib/firmware /lib/firmware/qca /lib/firmware/wlan /modem/image /btfw/image; do
    [ -d "$d" ] || continue
    printf '%s: %s entries\n' "$d" "$(ls "$d" 2>/dev/null | wc -l)"
done

section "key blobs (sha256)"
for f in /lib/firmware/adsp.mdt /lib/firmware/modem.mdt \
         /lib/firmware/qca/crbtfw21.tlv /lib/firmware/qca/crnv21.bin \
         /lib/firmware/wlanmdsp.mbn /lib/firmware/bdwlan.bin \
         /lib/firmware/tas2563_uCDSP.bin; do
    hash "$f"
done

section "wlan firmware set"
ls /lib/firmware 2>/dev/null | grep -E '^(bdwlan|wlanmdsp|WCNSS)' | head -n 40 || true

section "bluetooth firmware set"
ls /lib/firmware/qca 2>/dev/null | head -n 20 || true

section "expected but missing"
for f in /lib/firmware/qca/crbtfw21.tlv /lib/firmware/qca/crnv21.bin \
         /lib/firmware/tas2563_uCDSP.bin; do
    [ -e "$f" ] || printf 'missing: %s\n' "$f"
done

say ''
say 'AUDIT_FIRMWARE_DONE'
