#!/bin/bash
# Package NovaApps into an HTTP-served repo at out/apps
set -euo pipefail
OUT=/mnt/d/os-system/LinuxViolet/out
mkdir -p "$OUT/apps"
rm -rf /tmp/appdemo
mkdir -p /tmp/appdemo
cp "$OUT/ui/nova-demo" /tmp/appdemo/run
printf 'NAME=Nova Demo\nEXEC=run\nICON=D\n' > /tmp/appdemo/app.conf
chmod +x /tmp/appdemo/run
tar -czf "$OUT/apps/demo.tar.gz" -C /tmp/appdemo .
SHA=$(sha256sum "$OUT/apps/demo.tar.gz" | cut -d' ' -f1)
SIZE=$(wc -c < "$OUT/apps/demo.tar.gz")
echo "demo|Nova Demo|demo.tar.gz|$SHA|$SIZE" > "$OUT/apps/index.txt"
cat "$OUT/apps/index.txt"
ls -la "$OUT/apps"
