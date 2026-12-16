#!/bin/sh
# Read-only full hardware audit for NovaLinux (violet).
# Runs every subsystem audit and prints a compact summary.
# Usage: sh audit-hardware.sh [--no-dmesg]
# It writes NOTHING to the device; redirect stdout to a file if you want a log.
DIR=$(cd "$(dirname "$0")" && pwd)
NO_DM=
[ "$1" = "--no-dmesg" ] && NO_DM=--no-dmesg

printf 'NovaLinux hardware audit - %s\n' "$(date 2>/dev/null || echo 'date?')"
printf 'device: '
[ -r /proc/device-tree/model ] && tr -d '\0' </proc/device-tree/model
printf '\n'

for s in kernel firmware network audio camera sensors power; do
    printf '\n########## %s ##########\n' "$s"
    if [ "$s" = kernel ]; then
        sh "$DIR/audit-$s.sh" $NO_DM
    else
        sh "$DIR/audit-$s.sh"
    fi
done

printf '\nAUDIT_HARDWARE_DONE\n'
