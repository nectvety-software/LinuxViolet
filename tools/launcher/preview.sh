#!/bin/bash
# Render every launcher screen on the host (no device, no DRM) to PNG:
#   ./preview.sh            -> preview-out/{home,store,busy,...}.png
# Needs gcc and python3; see preview.c for the mocked nova-ui surface.
set -euo pipefail
cd "$(dirname "$0")"
OUT=preview-out
mkdir -p "$OUT"
WALL="-DNOVA_WALLPAPER_FILE=\"$PWD/../ui-kit/wallpapers/nova.jpg\""
gcc -O1 -I../ui-kit -I../vqg/engine -I.. $WALL preview.c ../media/nova-media.c \
	../ui-kit/nova-status.c ../ui-kit/nova-kb.c -o preview -lm
./preview
for f in ./*.ppm; do
	base=$(basename "$f" .ppm)
	python3 ../qeaf/ppm2png.py "$f" "$OUT/$base.png"
done
mv ./*.ppm "$OUT"/
rm -f preview
echo "rendered into $OUT/"
