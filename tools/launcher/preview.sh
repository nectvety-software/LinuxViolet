#!/bin/bash
# Render every launcher screen on the host (no device, no DRM) to PNG:
#   ./preview.sh            -> preview-out/{home,store,busy,...}.png
# Needs gcc and python3; see preview.c for the mocked nova-ui surface.
set -euo pipefail
cd "$(dirname "$0")"
OUT=preview-out
mkdir -p "$OUT"
gcc -O1 -I../ui-kit preview.c -o preview -lm
./preview
for f in ./*.ppm; do
	base=$(basename "$f" .ppm)
	python3 ../qeaf/ppm2png.py "$f" "$OUT/$base.png"
done
mv ./*.ppm "$OUT"/
rm -f preview
echo "rendered into $OUT/"
