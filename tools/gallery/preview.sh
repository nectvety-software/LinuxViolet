#!/bin/bash
# Render the nova-gallery UI on the host (no DRM, no device) to PNG and,
# with NOVA_PREVIEW_TEST=1, run the vault interaction test.
#   bash tools/gallery/preview.sh
# Output: out/gallery-preview/{gallery_grid,gallery_library,...}.png
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/gallery-preview
gcc -O1 -I tools/ui-kit -I tools/camera -o out/gallery-preview-bin \
    tools/gallery/preview.c tools/ui-kit/nova-status.c \
    tools/ui-kit/nova-home-indicator.c -lm
./out/gallery-preview-bin
for f in out/gallery-preview/*.ppm; do
	python3 tools/qeaf/ppm2png.py "$f" "${f%.ppm}.png"
done
