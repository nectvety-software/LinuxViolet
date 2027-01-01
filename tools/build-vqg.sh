#!/bin/bash
# Build the vendored VQGraphies + VQE engine into a static aarch64 archive.
set -euo pipefail
ROOT=/mnt/d/os-system/LinuxViolet
VQG=$ROOT/tools/vqgraphies
OUT=$ROOT/out/vqg
CC=${VQG_CC:-aarch64-linux-gnu-gcc-12}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

mkdir -p "$OUT/obj"
CFLAGS=(-std=c99 -O2 -static -I"$VQG/include" -I"$VQG/engine" -I"$VQG" -I"$VQG/src" -w)

OBJS=()
for src in "$VQG"/src/*.c "$VQG"/engine/vqe.c "$VQG"/engine/vqe_draw.c \
           "$VQG"/engine/vqe_font.c "$VQG"/engine/vqe_display.c \
           "$VQG"/engine/vqe_path.c; do
    obj="$OUT/obj/$(basename "${src%.c}").o"
    OBJS+=("$obj")
    "$CC" "${CFLAGS[@]}" -c "$src" -o "$obj" &
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
done
wait

aarch64-linux-gnu-ar rcs "$OUT/libvqg.a" "${OBJS[@]}"
echo "built $OUT/libvqg.a ($(stat -c%s "$OUT/libvqg.a") bytes)"
