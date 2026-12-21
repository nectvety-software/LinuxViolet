#!/bin/bash
# Cross-build FFmpeg 9.1 shared libraries for aarch64 musl with zig.
#
# This replaces the Alpine-built FFmpeg under /opt/ffmpeg/lib that the media
# players dlopen (LEGACY dependency). Source is cached outside the repo.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=${FFMPEG_VER:-9.1}
SRC=${FFMPEG_SRC:-/root/build/ffmpeg}
PREFIX=${FFMPEG_STAGE:-/root/build/ffmpeg/root}
ZIG=${ZIG:-/root/zig/zig}

[ -x "$ZIG" ] || { echo "build_ffmpeg: missing zig at $ZIG" >&2; exit 1; }
mkdir -p "$SRC"
cd "$SRC"
if [ ! -f "ffmpeg-$VER.tar.xz" ]; then
    curl -sfL -o "ffmpeg-$VER.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
fi
[ -d "ffmpeg-$VER" ] || tar xJf "ffmpeg-$VER.tar.xz"
cd "ffmpeg-$VER"

if [ ! -f config.mak ]; then
    ./configure \
        --prefix=/usr \
        --target-os=linux \
        --arch=aarch64 \
        --enable-cross-compile \
        --cc="$ZIG cc -target aarch64-linux-musl" \
        --cxx="$ZIG c++ -target aarch64-linux-musl" \
        --ar="aarch64-linux-gnu-ar" \
        --ranlib="aarch64-linux-gnu-ranlib" \
        --nm="aarch64-linux-gnu-nm" \
        --strip="aarch64-linux-gnu-strip" \
        --enable-shared \
        --disable-static \
        --disable-programs \
        --disable-doc \
        --disable-autodetect \
        --enable-avcodec \
        --enable-avformat \
        --enable-avutil \
        --enable-swresample \
        --enable-swscale \
        --disable-vulkan \
        --disable-vaapi \
        --disable-vdpau \
        --disable-cuda \
        --disable-cuvid \
        --disable-nvenc \
        --disable-ffnvcodec \
        --disable-libdrm \
        --disable-zlib \
        --extra-cflags="-O2"
fi

make -j"$(nproc)"
rm -rf "$PREFIX"
make DESTDIR="$PREFIX" install
echo "=== installed libraries ==="
find "$PREFIX" -name 'libav*.so*' -printf '%p %s\n' | head -12
