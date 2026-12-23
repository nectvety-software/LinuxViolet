#!/bin/bash
# Render the nova-files UI on the host (no DRM, no device) to PNG.
#   bash tools/files/preview.sh
# Output: out/files-preview/{files,files_sub,files_fav,files_recent,files_settings}.png
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/files-preview
gcc -O1 -I tools/ui-kit -I tools/camera -o out/files-preview-bin tools/files/preview.c tools/ui-kit/nova-status.c tools/ui-kit/nova-kb.c tools/ui-kit/nova-clipboard.c tools/ui-kit/nova-copypaste.c tools/ui-kit/nova-copypaste-ui.c tools/ui-kit/nova-home-indicator.c -lm
./out/files-preview-bin
for f in out/files-preview/*.ppm; do
	python3 tools/qeaf/ppm2png.py "$f" "${f%.ppm}.png"
done
