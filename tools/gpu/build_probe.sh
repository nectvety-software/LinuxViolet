#!/bin/bash
# Builds and runs the EGL/GLES2 blit probe on the host (Mesa llvmpipe/swrast).
# Mirrors what the VQE GLES backend will do: RGB565 canvas -> texture -> quad.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$ROOT/out/gpu
mkdir -p "$OUT"
gcc -O2 -Wall -Wextra -o "$OUT/gles_blit" "$ROOT/tools/gpu/gles_blit.c" \
    -lEGL -lGLESv2 -lm
EGL_PLATFORM=surfaceless "$OUT/gles_blit" "$OUT/gles-probe.ppm"
file "$OUT/gles-probe.ppm"
sha256sum "$OUT/gles-probe.ppm"
