#!/bin/bash
# Build the VQE / Nova UI GLES backend test binaries for aarch64 musl.
# Requires the Mesa Zink/Turnip runtime built in /root/build/mesa
# (see docs/GPU_ACCELERATION_AARCH64.md). Host CPU builds stay unaffected.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$ROOT/out/gpu
CC=${ZIG_CC:-/root/zig/zig}
MESA=${MESA_BUILD:-/root/build/mesa}
GL_INC=${GL_INC:-$MESA/gl-include}
GL_LIB=${GL_LIB:-$MESA/gl-lib}
mkdir -p "$OUT" "$GL_INC" "$GL_LIB"

if [ ! -f "$GL_INC/EGL/egl.h" ] || [ ! -f "$GL_INC/GLES2/gl2.h" ]; then
    cp -a "$MESA/mesa-26.3.2/include/EGL" "$MESA/mesa-26.3.2/include/GLES2" "$GL_INC/"
    if [ -d /usr/include/KHR ]; then cp -a /usr/include/KHR "$GL_INC/"; fi
fi
if [ ! -e "$GL_LIB/libEGL.so" ] || [ ! -e "$GL_LIB/libGLESv2.so" ]; then
    if [ -f "$OUT/mesa-a64/libEGL.so.1.0.0" ]; then
        ln -sf "$OUT/mesa-a64/libEGL.so.1.0.0" "$GL_LIB/libEGL.so"
        ln -sf "$OUT/mesa-a64/libGLESv2.so.2.0.0" "$GL_LIB/libGLESv2.so"
    else
        # no out/gpu/mesa-a64 on this host: link against the staged runtime
        # (tools/gpu/stage_gpu_runtime.sh -> /root/build/gpu-stage)
        stage=${GPU_STAGE:-/root/build/gpu-stage}
        ln -sf "$stage/usr/lib/libEGL.so.1.0.0" "$GL_LIB/libEGL.so"
        ln -sf "$stage/usr/lib/libGLESv2.so.2.0.0" "$GL_LIB/libGLESv2.so"
    fi
fi

COMMON=(-target aarch64-linux-musl -dynamic -O2 -std=gnu99 -DVQG_ENABLE_GLES
        -I"$ROOT/tools/vqgraphies/engine" -I"$ROOT/tools/vqgraphies/include"
        -I"$ROOT/tools/vqgraphies/src" -I"$GL_INC"
        -L"$GL_LIB" -Wl,-rpath,/usr/lib)
ENGINE=("$ROOT/tools/vqgraphies/engine/vqe.c"
        "$ROOT/tools/vqgraphies/engine/vqe_draw.c"
        "$ROOT/tools/vqgraphies/engine/vqe_font.c"
        "$ROOT/tools/vqgraphies/engine/vqe_display.c"
        "$ROOT/tools/vqgraphies/engine/vqe_path.c"
        "$ROOT/tools/vqgraphies/src/vqg_gles.c")

"$CC" cc "${COMMON[@]}" -o "$OUT/vqg_gles_test" \
    "$ROOT/tools/gpu/vqg_gles_test.c" "${ENGINE[@]}" -lEGL -lGLESv2 -lm
"$CC" cc "${COMMON[@]}" -o "$OUT/gles_frame_test" \
    "$ROOT/tools/gpu/gles_frame_test.c" "$ROOT/tools/vqgraphies/src/vqg_gles.c" \
    -lEGL -lGLESv2 -lm
"$CC" cc "${COMMON[@]}" -o "$OUT/gles_backend_test" \
    "$ROOT/tools/gpu/gles_backend_test.c" "$ROOT/tools/vqgraphies/src/vqg_gles.c" \
    -lEGL -lGLESv2 -lm
# Plain EGL/GLES bring-up probe (step-by-step; no VQE code).
"$CC" cc -target aarch64-linux-musl -dynamic -O2 -std=gnu99 \
    -I"$GL_INC" -L"$GL_LIB" -Wl,-rpath,/usr/lib \
    -o "$OUT/egl_info" "$ROOT/tools/gpu/egl_info.c" -lEGL -lGLESv2
# Direct Turnip KGSL Vulkan probe (no system Vulkan loader).
"$CC" cc -target aarch64-linux-musl -dynamic -O2 \
    -I"$MESA/mesa-26.3.2/include" -o "$OUT/kgsl_vk_probe" \
    "$ROOT/tools/gpu/kgsl_vk_probe.c" -ldl

ls -l "$OUT/vqg_gles_test" "$OUT/gles_frame_test" \
      "$OUT/gles_backend_test" "$OUT/egl_info" "$OUT/kgsl_vk_probe"
