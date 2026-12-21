#!/bin/bash
# Builds and runs the EGL/GLES2 backend probes on the host (Mesa llvmpipe).
# Mirrors what the VQE GLES backend does: RGB565 canvas -> texture -> quad,
# plus the vqg_gles primitive backend and its CPU fallback contract.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$ROOT/out/gpu
mkdir -p "$OUT"

gcc -O2 -Wall -Wextra -o "$OUT/gles_blit" "$ROOT/tools/gpu/gles_blit.c" \
    -lEGL -lGLESv2 -lm
EGL_PLATFORM=surfaceless "$OUT/gles_blit" "$OUT/gles-probe.ppm"

gcc -O2 -Wall -Wextra -I"$ROOT/tools/vqgraphies/src" -DVQG_ENABLE_GLES \
    -o "$OUT/gles_backend_test" \
    "$ROOT/tools/gpu/gles_backend_test.c" \
    "$ROOT/tools/vqgraphies/src/vqg_gles.c" \
    -lEGL -lGLESv2 -lm
EGL_PLATFORM=surfaceless VQG_BACKEND=gles \
    "$OUT/gles_backend_test" "$OUT/gles-backend.ppm"
VQG_BACKEND=cpu "$OUT/gles_backend_test" "$OUT/gles-backend-cpu.ppm"

gcc -O2 -Wall -Wextra -I"$ROOT/tools/qeaf/include" \
    -o "$OUT/bench_qeaf" "$ROOT/tools/gpu/bench_qeaf.c" -lm
"$OUT/bench_qeaf" | tee "$OUT/bench_qeaf.txt"

file "$OUT"/gles-*.ppm
sha256sum "$OUT"/gles-*.ppm
