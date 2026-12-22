#!/bin/bash
# Stage the built GPU runtime for build/build_native_initramfs.sh NATIVE_GPU=1.
# Inputs are the self-built aarch64-musl artifacts in out/gpu (Mesa Zink +
# Turnip KGSL, Khronos Vulkan loader, libdrm, ICD manifest, GPU tests).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SRC=${GPU_SRC:-$ROOT/out/gpu}
STAGE=${GPU_STAGE:-/root/build/gpu-stage}
MESA=$SRC/mesa-a64

mkdir -p "$STAGE/usr/lib" "$STAGE/usr/share/vulkan/icd.d" "$STAGE/usr/bin"
for lib in libEGL.so.1.0.0 libGLESv2.so.2.0.0 libgallium-26.3.2.so \
           libvulkan.so.1.4.363 libvulkan_freedreno.so libdrm.so.2.134.0; do
    [ -f "$MESA/$lib" ] || { echo "missing $MESA/$lib" >&2; exit 1; }
    install -m 0755 "$MESA/$lib" "$STAGE/usr/lib/$lib"
done
ln -sf libEGL.so.1.0.0 "$STAGE/usr/lib/libEGL.so.1"
ln -sf libGLESv2.so.2.0.0 "$STAGE/usr/lib/libGLESv2.so.2"
ln -sf libvulkan.so.1.4.363 "$STAGE/usr/lib/libvulkan.so.1"
ln -sf libdrm.so.2.134.0 "$STAGE/usr/lib/libdrm.so.2"
install -m 0644 "$SRC/icd.d/freedreno_icd.aarch64.json" \
    "$STAGE/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json"
for b in vqg_gles_test gles_frame_test kgsl_vk_probe; do
    if [ -x "$SRC/$b" ]; then
        install -m 0755 "$SRC/$b" "$STAGE/usr/bin/$b"
    fi
done
echo "staged GPU runtime -> $STAGE"
ls -lh "$STAGE/usr/lib" "$STAGE/usr/bin"
