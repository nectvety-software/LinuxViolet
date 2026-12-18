#!/bin/bash
# Render the nova-iot UI on the host (no DRM, no device) to PNG.
#   bash tools/iot/preview.sh
# Output: out/iot-preview/*.png
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/iot-preview
gcc -O1 -I tools/ui-kit -I tools/iot -o out/iot-preview-bin \
	tools/iot/preview.c tools/ui-kit/nova-kb.c tools/iot/iot_core.c -lm
./out/iot-preview-bin
for f in out/iot-preview/*.ppm; do
	python3 tools/qeaf/ppm2png.py "$f" "${f%.ppm}.png"
	rm -f "$f"
done
echo "rendered $(ls out/iot-preview/*.png | wc -l) screens in out/iot-preview/"
