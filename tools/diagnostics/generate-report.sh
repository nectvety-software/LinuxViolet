#!/bin/sh
# Read-only audit report generator. Writes logs only to the output directory
# (default: /tmp/nova-hw-audit-<timestamp>), never to the device, kernel,
# firmware or any partition.
# Usage: sh generate-report.sh [OUTDIR]
DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-/tmp/nova-hw-audit-$(date +%Y%m%d-%H%M%S 2>/dev/null || echo now)}
mkdir -p "$OUT" || exit 1

for s in kernel firmware network audio camera sensors power; do
    sh "$DIR/audit-$s.sh" >"$OUT/$s.log" 2>&1
done
sh "$DIR/audit-hardware.sh" >"$OUT/full.log" 2>&1

{
    echo "# NovaLinux hardware audit report"
    echo
    echo "- Generated: $(date 2>/dev/null || echo unknown)"
    echo "- Device: $( [ -r /proc/device-tree/model ] && tr -d '\0' </proc/device-tree/model )"
    echo "- Kernel: $(uname -a 2>/dev/null)"
    echo "- Boot cmdline: $(cat /proc/cmdline 2>/dev/null)"
    echo
    echo "| Log | Lines |"
    echo "|---|---|"
    for f in "$OUT"/*.log; do
        echo "| $(basename "$f") | $(wc -l <"$f") |"
    done
} >"$OUT/summary.md"

printf 'report: %s\n' "$OUT"
printf 'summary: %s/summary.md\n' "$OUT"
