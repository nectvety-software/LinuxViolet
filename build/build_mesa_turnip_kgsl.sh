#!/bin/bash
# Cross-builds Mesa Turnip (Vulkan, Adreno) with the KGSL kernel backend for
# aarch64 musl using zig cc. This is the only maintained Mesa path that talks
# to Qualcomm's KGSL (Freedreno Gallium KGSL is not planned upstream).
#
# Dependencies are all built by this project: zlib static and libdrm (see
# build/build_ffmpeg.sh and the Mesa sysroot notes). No Alpine package is used.
set -euo pipefail
SYS=${MESA_SYSROOT:-/root/build/mesa/sysroot}
ZIG=${ZIG:-/root/zig/zig}
MESA_VER=${MESA_VER:-26.3.2}
SRC=${MESA_SRC:-/root/build/mesa}
ZVER=1.3.1

[ -x "$ZIG" ] || { echo "missing zig at $ZIG" >&2; exit 1; }
mkdir -p "$SRC" "$SYS/usr/lib/pkgconfig" "$SYS/usr/include"
cd "$SRC"

# --- zlib (Turnip's renderdoc output helper links gz*) -----------------------
mkdir -p /root/build/zlib && cd /root/build/zlib
[ -f "zlib-$ZVER.tar.gz" ] || curl -sfL -o "zlib-$ZVER.tar.gz" "https://zlib.net/zlib-$ZVER.tar.gz"
[ -d "zlib-$ZVER" ] || tar xzf "zlib-$ZVER.tar.gz"
cd "zlib-$ZVER"
if [ ! -f libz.a ]; then
    mkdir -p obj
    for f in adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback \
             inffast inflate inftrees trees uncompr zutil; do
        "$ZIG" cc -target aarch64-linux-musl -O2 -fPIC -c "$f.c" -o "obj/$f.o"
    done
    "$ZIG" ar rcs libz.a obj/*.o
fi
cp -f libz.a "$SYS/usr/lib/libz.a"
cp -f zlib.h zconf.h "$SYS/usr/include/"
cat > "$SYS/usr/lib/pkgconfig/zlib.pc" <<EOF
prefix=/usr
exec_prefix=\${prefix}
libdir=/usr/lib
includedir=/usr/include

Name: zlib
Description: zlib compression library
Version: $ZVER
Libs: -L\${libdir} -lz
Cflags: -I\${includedir}
EOF

# --- Mesa Turnip with the KGSL backend --------------------------------------
cd "$SRC"
if [ ! -f "$SRC/mesa-$MESA_VER.tar.xz" ]; then
    curl -sfL -o "mesa-$MESA_VER.tar.xz" "https://archive.mesa3d.org/mesa-$MESA_VER.tar.xz"
fi
[ -d "mesa-$MESA_VER" ] || tar xJf "mesa-$MESA_VER.tar.xz"
cd "mesa-$MESA_VER"

cat > "$SRC/cross-aarch64-musl.ini" <<EOF
[binaries]
c = ['$ZIG', 'cc', '-target', 'aarch64-linux-musl']
cpp = ['$ZIG', 'c++', '-target', 'aarch64-linux-musl']
ar = 'aarch64-linux-gnu-ar'
strip = 'aarch64-linux-gnu-strip'
pkg-config = '/usr/bin/pkg-config'
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF

if [ ! -d build-turnip ]; then
    PKG_CONFIG_SYSROOT_DIR="$SYS" PKG_CONFIG_LIBDIR="$SYS/usr/lib/pkgconfig" \
    meson setup build-turnip --cross-file "$SRC/cross-aarch64-musl.ini" \
        --prefix=/usr --libdir=lib --buildtype=release \
        -Dplatforms= \
        -Dgallium-drivers= \
        -Dvulkan-drivers=freedreno \
        -Dfreedreno-kmds=kgsl \
        -Dglx=disabled \
        -Dglvnd=disabled \
        -Degl=disabled \
        -Dgles1=disabled \
        -Dgles2=disabled \
        -Dllvm=disabled \
        -Dshared-glapi=disabled \
        -Dgbm=disabled \
        -Dzstd=disabled \
        -Dzlib=enabled \
        -Dexpat=disabled \
        -Dlmsensors=disabled \
        -Dvalgrind=disabled \
        -Dlibunwind=disabled \
        -Dshader-cache=disabled
fi
ninja -C build-turnip
ls -l build-turnip/src/freedreno/vulkan/libvulkan_freedreno.so
