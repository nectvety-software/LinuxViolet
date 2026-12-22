# Mesa softpipe cho aarch64 musl (không Alpine)

> **Cập nhật 2026-12-22:** softpipe chỉ còn là lịch sử/fallback phần mềm.
> Adreno 612 đã chạy thật qua Mesa Zink + Turnip KGSL; xem
> `GPU_ACCELERATION_AARCH64.md` và `GPU_ACCELERATION_AUDIT.md`.

Mục tiêu: có driver Mesa thật cho Nova Native Userspace. Vì kernel violet chỉ có
KGSL (không có `drm/msm` GPU), driver khả thi là **softpipe** (software
rasterizer của Mesa, không cần LLVM) - nhưng đây là Mesa thật, build từ nguồn,
để backend `vqg_gles` chạy được bằng EGL/GLES thay vì phải có Adreno.

## 1. Kết quả build

Đã cross-build thành công bằng `zig cc -target aarch64-linux-musl`:

| Artifact | Kích thước |
|---|---|
| `libEGL.so.1.0.0` | 3.898.776 B |
| `libGLESv2.so.2.0.0` | 257.176 B |
| `libgallium-26.3.2.so` (softpipe DRI) | 85.316.528 B (chưa strip) |

Nguồn: Mesa 26.3.2 (`archive.mesa3d.org`), libdrm 2.4.134
(`dri.freedesktop.org`), mako/meson/ninja trên Ubuntu.

## 2. Công thức

### libdrm (aarch64 musl) vào sysroot
```sh
SYS=/root/build/mesa/sysroot
# tải libdrm-2.4.134.tar.xz, giải nén
meson setup build-a64 --cross-file cross-libdrm.ini --prefix=/usr --libdir=lib \
  -Dtests=false -Dman-pages=disabled -Dvalgrind=disabled \
  -Dintel=disabled -Dradeon=disabled -Damdgpu=disabled \
  -Dnouveau=disabled -Dvmwgfx=disabled
ninja -C build-a64 && DESTDIR=$SYS ninja -C build-a64 install
```
cross file: `c = ['/root/zig/zig','cc','-target','aarch64-linux-musl']`,
`ar = 'aarch64-linux-gnu-ar'`, host_machine linux/aarch64/little.

### Mesa
```sh
export PKG_CONFIG_SYSROOT_DIR=$SYS
export PKG_CONFIG_LIBDIR=$SYS/usr/lib/pkgconfig
meson setup build-a64 --cross-file cross-mesa.ini --buildtype=release \
  -Dplatforms= -Dgallium-drivers=softpipe -Dvulkan-drivers= \
  -Dglx=disabled -Dglvnd=disabled -Degl=enabled -Dgles1=disabled \
  -Dgles2=enabled -Dllvm=disabled -Dshared-glapi=disabled -Dgbm=disabled \
  -Dzstd=disabled -Dzlib=disabled -Dexpat=disabled -Dlmsensors=disabled \
  -Dvalgrind=disabled -Dlibunwind=disabled -Dshader-cache=disabled
ninja -C build-a64
```

### Các workaround bắt buộc (do zig/lld + meson)
1. **Thin archive:** meson tạo `ar ... T` cho static lib không install; lld của
   zig không đọc được. Vá tạm `mesonbuild/backend/ninjabackend.py`:
   `produce_thin_archive = False`.
2. **Version script `.sym`:** zig cc từ chối đuôi `.sym`. Bỏ dòng
   `-Wl,--version-script` trong `src/gallium/targets/dri/meson.build` và
   `src/egl/meson.build` (chỉ giới hạn symbol export, không ảnh hưởng chức năng).
3. Không dùng `wpa_supplicant`-style LTO/thin-LTO; buildtype release.

## 3. Chạy trên máy - còn chặn

`libEGL`/`libGLESv2`/`libgallium` là **shared library musl động**. Initramfs
native hiện chỉ có binary **static** và không có:
- `/lib/ld-musl-aarch64.so.1` (dynamic loader),
- `libc.so` musl động.

Để dùng Mesa trên máy cần build **musl động do dự án tự quản lý** (loader +
libc.so) rồi đóng cùng các .so này vào initramfs. Đó là bước "musl tự quản lý"
đã ghi trong kế hoạch, chưa làm.

Trong lúc chờ, backend `vqg_gles` được phát triển trên host llvmpipe (xem
`tools/gpu/README.md`).

## 4. Giới hạn

- softpipe là software renderer: chậm hơn cả CPU 2D của VQE cho blit đơn giản,
  nhưng là đường duy nhất để chạy code GLES thật trên máy khi chưa có driver
  GPU kernel.
- Không phải GPU acceleration; Adreno 612 vẫn không có driver Mesa cho KGSL
  (xem `GPU_ACCELERATION_AUDIT.md`).
- Chưa strip/size-optimize, chưa đóng gói vào initramfs.
