#!/bin/bash
# Render the NovaLinux boot screen on the host (no DRM/device) to PNG.
#   bash tools/bootui/preview.sh
# Output: out/bootui/boot-loading.png, out/bootui/boot-ready.png
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/bootui
gcc -O2 -Wall -Wextra -o out/bootui-preview-bin tools/bootui/nova-boot.c -lm
cat > out/bootui/sample.log <<'EOF'
Khởi động NovaLinux cho violet
Gắn hệ thống tệp ảo
Gắn USB gadget (RNDIS)
Mạng USB usb0 · 192.168.42.1
Gắn userdata /opt
Nạp firmware modem
Nạp firmware Bluetooth
Khởi động Wi-Fi (QRTR + WLFW)
EOF
./out/bootui-preview-bin --font tools/bootui/fonts/Ubuntu.ttf \
    --fallback-font tools/ui-kit/fonts/Roboto-wd75.ttf \
    --log out/bootui/sample.log \
    --preview out/bootui/boot-loading.ppm \
    --preview-mobile ok --preview-wifi loading --preview-fw loading \
    --preview-time-ms 1250
./out/bootui-preview-bin --font tools/bootui/fonts/Ubuntu.ttf \
    --fallback-font tools/ui-kit/fonts/Roboto-wd75.ttf \
    --log out/bootui/sample.log \
    --preview out/bootui/boot-ready.ppm \
    --preview-mobile ok --preview-wifi ok --preview-fw ok \
    --preview-time-ms 2600
for f in out/bootui/boot-loading.ppm out/bootui/boot-ready.ppm; do
    python3 tools/qeaf/ppm2png.py "$f" "${f%.ppm}.png"
done
