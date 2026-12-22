# GPU Acceleration trên Adreno 612 (KGSL + Turnip + Zink)

Ngày: 2026-12-22. Đây là tài liệu build/tích hợp cho GPU thật trên `violet`
(kernel 4.14 KGSL, không `drm/msm` GPU). Kiểm thử/audit: xem
`GPU_ACCELERATION_AUDIT.md`; số đo: `performance/GPU_ACCELERATION_REPORT.md`.

## 1. Thành phần

| Thành phần | Vai trò | Nguồn |
|---|---|---|
| Turnip KGSL ICD (`libvulkan_freedreno.so`) | Vulkan 1.3 trên `/dev/kgsl-3d0` | Mesa 26.3.2, `-Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl` |
| Khronos Vulkan loader (`libvulkan.so.1.4.363`) | `libvulkan.so.1` cho Zink/app | Vulkan-Loader tag `vulkan-sdk-1.4.363.0` |
| Mesa EGL/GLES2 + Zink (`libEGL`, `libGLESv2`, `libgallium`) | OpenGL ES qua Vulkan | Mesa 26.3.2, `-Dgallium-drivers=zink` |
| libdrm 2.4.134 | DRI screen probe trong EGL surfaceless | sysroot `/root/build/mesa/sysroot` |
| Adreno firmware | ZAP/SQE/RGMU | `vendor.img` LineageOS 23.2: `a612_zap.*`, `a612_rgmu.bin`, `a630_sqe.fw` |

Lưu ý: Gallium `freedreno` không hỗ trợ KGSL; OpenGL ES đi qua **Zink**.

## 2. Sysroot và Mesa

Các file nguồn/đích thực tế trên host build:

```sh
MESA=/root/build/mesa/mesa-26.3.2
SYS=/root/build/mesa/sysroot
# zlib 1.3.1 tĩnh PIC + libdrm 2.4.134 aarch64 musl đã cài vào $SYS
export PKG_CONFIG_SYSROOT_DIR=$SYS
export PKG_CONFIG_LIBDIR=$SYS/usr/lib/pkgconfig
```

Vá cục bộ đã áp dụng trong cây Mesa (không cần patch nếu build lại đúng cách):

1. `meson.build`: khi `-Dfreedreno-kmds=kgsl`, Mesa upstream đặt
   `system_has_kms_drm=false` (bỏ libdrm) làm EGL surfaceless không tạo được
   DRI screen Zink (`HAVE_LIBDRM` không định nghĩa). Đổi thành
   `system_has_kms_drm = true` để giữ `HAVE_LIBDRM` + `dep_libdrm`.
2. `src/vulkan/meson.build`: zig lld không nhận `--version-script` với file
   `.sym`; copy `vulkan.sym` -> `vulkan.map` và dùng
   `-Wl,--version-script=/path/vulkan.map`.
3. `src/freedreno/vulkan/meson.build`: bỏ `dep_elf` (Turnip không dùng libelf,
   chỉ RADV dùng).
4. `src/vulkan/wsi/meson.build`: bỏ `dep_libudev` (surfaceless, sysroot musl
   không có udev; WSI trưng bày không build).

Cấu hình + build:

```sh
cd $MESA
meson setup build-zink-a64 --cross-file=/root/build/mesa/cross-aarch64-musl.ini \
  --buildtype=release -Dplatforms= -Dgallium-drivers=zink \
  -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
  -Dglx=disabled -Dglvnd=disabled -Degl=enabled -Dgles1=disabled -Dgles2=enabled \
  -Dllvm=disabled -Dshared-glapi=disabled -Dgbm=disabled -Dzstd=disabled \
  -Dzlib=enabled -Dexpat=disabled -Dlmsensors=disabled -Dvalgrind=disabled \
  -Dlibunwind=disabled -Dshader-cache=disabled -Dvideo-codecs= -Dbuild-tests=false -Dtools=
ninja -C build-zink-a64 \
  src/gallium/targets/dri/libgallium-26.3.2.so \
  src/egl/libEGL.so.1.0.0 \
  src/mesa/glapi/es2api/libGLESv2.so.2.0.0 \
  src/freedreno/vulkan/libvulkan_freedreno.so
```

Cross file `/root/build/mesa/cross-aarch64-musl.ini` dùng
`c = ['/root/zig/zig','cc','-target','aarch64-linux-musl']`,
`cpp = ['/root/zig/zig','c++','-target','aarch64-linux-musl']`,
`ar = 'aarch64-linux-gnu-ar'`, host machine linux/aarch64.

## 3. Vulkan Loader 1.4.363

Tải `Vulkan-Headers` + `Vulkan-Loader` tag `vulkan-sdk-1.4.363.0`:

```sh
cmake -S /root/build/vulkan/headers-src -B /root/build/vulkan/headers-build \
  -DCMAKE_INSTALL_PREFIX=/root/build/vulkan/headers-install \
  -DVULKAN_HEADERS_ENABLE_INSTALL=ON
cmake --install /root/build/vulkan/headers-build

cmake -S /root/build/vulkan/loader-src -B /root/build/vulkan/loader-build-a64 \
  -G Ninja -DCMAKE_TOOLCHAIN_FILE=out/gpu/cross-aarch64-musl.cmake \
  -DVULKAN_HEADERS_INSTALL_DIR=/root/build/vulkan/headers-install \
  -DBUILD_TESTS=OFF -DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF \
  -DBUILD_WSI_WAYLAND_SUPPORT=OFF -DBUILD_WSI_DIRECTFB_SUPPORT=OFF \
  -DUSE_GAS=OFF -DCMAKE_BUILD_TYPE=Release
# zig lld không nhận -Xlinker --dependency-file; link thủ công:
cd /root/build/vulkan/loader-build-a64
/root/zig/zig cc -target aarch64-linux-musl -fPIC -O3 -DNDEBUG -shared \
  -Wl,-soname,libvulkan.so.1 -o loader/libvulkan.so.1.4.363 \
  loader/CMakeFiles/vulkan.dir/*.o -ldl -lm
```

(`-DUSE_GAS=OFF` bỏ bằng assembly của loader; đủ cho Turnip/Zink. Loader
truyền `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr` bình thường.)

## 4. Firmware

Trích từ `vendor.img` của
`lineage-23.2-20261202-nightly-violet-signed.zip`
(brotli `vendor.new.dat.br` + `sdat2img.py` + `debugfs`):

```sh
debugfs -R 'dump /firmware/a630_sqe.fw a630_sqe.fw' vendor.img
debugfs -R 'dump /firmware/a612_zap.mdt a612_zap.mdt' vendor.img
# ... a612_zap.b00/.b01/.b02/.elf, a612_rgmu.bin
```

Hashtag dùng trong ảnh (2026-12-22):
`a630_sqe.fw` sha256 `36298bd53ea3666413d288a3a3f5266f67fcb6db038a0a481af5869d1c17859c`
(32.136 B); `a612_zap.elf` `ed92b6f14e2be32dc5b873fc48c37a6a22ee23038a544065bc51a773724f4c06`;
`a612_rgmu.bin` `5021c4d0...`; `.b00/.b01/.b02/.mdt` giống bản MIUI.
**Không dùng** `a630_sqe.fw` 31.792 B (`a1562943...`) / `a612_zap.elf`
`a96583ca...` của MIUI cũ: gây CP page fault lúc khởi động GPU.

## 5. Build backend VQE/Nova UI và stage runtime

```sh
bash tools/gpu/build_vqg_gles.sh     # vqg_gles_test, gles_frame_test, kgsl_vk_probe
bash tools/gpu/stage_gpu_runtime.sh  # -> /root/build/gpu-stage
```

`build_vqg_gles.sh` dùng headers trong `/root/build/mesa/gl-include`
(EGL/GLES2/KHR) và link `out/gpu/mesa-a64/libEGL.so.1.0.0` +
`libGLESv2.so.2.0.0`.

## 6. Build ảnh và kiểm tra

```sh
cd /mnt/d/os-system/LinuxViolet
NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 NATIVE_MEDIA=1 NATIVE_GPU=1 \
  NATIVE_INITRAMFS_OUT=$PWD/out/native/initramfs-nova-native-gpu.cpio.lzma \
  bash build/build_native_initramfs.sh
NATIVE_INITRAMFS=$PWD/out/native/initramfs-nova-native-gpu.cpio.lzma \
  NATIVE_BOOT_OUT=$PWD/out/boot-nova-native-gpu.img bash build/build_native_boot.sh
```

Kết quả 2026-12-22:

| Artifact | Size | SHA-256 |
|---|---:|---|
| `out/native/initramfs-nova-native-gpu.cpio.lzma` | 26.947.939 B | `2b6b94302f247043e51c1feaa7a163d67f7540888ad7cbda64935d2323f66cab` |
| `out/boot-nova-native-gpu.img` | 46.518.272 B | `30096bb0f20d04013767d0f10e43fe9f03c4526e2b387e6b18b8e60dfc5dce1c` |

`boot_verify=OK` (ramdisk nhúng khớp initramfs). Chưa flash trong phiên này.

Chạy trên máy (runtime upload vào `/usr/lib`, firmware vào `/lib/firmware`,
hoặc sau khi flash boot mới):

```sh
VQG_BACKEND=gles /usr/bin/vqg_gles_test --frames 60 --out /tmp/vqe.ppm
VQG_BACKEND=cpu  /usr/bin/vqg_gles_test --frames 60 --out /tmp/vqe-cpu.ppm
VQG_BACKEND=gles /usr/bin/gles_frame_test
/usr/bin/kgsl_vk_probe /usr/lib/libvulkan_freedreno.so 500
```

## 7. Backend VQE / Nova UI

- `tools/vqgraphies/src/vqg_gles.{c,h}` (đồng bộ sang `tools/vqg`):
  EGL surfaceless + GLES2 FBO; shader SDF cho rounded rect/border/gradient/
  circle/line/arc; shader mask A8 (glyph/icon, có shear italic); texture RGBA
  cho ảnh mode 2/3 và mask 16-bit mode 1; cache texture; clip chữ nhật/bo góc +
  group opacity; đọc FBO về canvas `0x00RRGGBB`.
- `vqe_display_refresh()`: nếu `VQG_BACKEND=gles`, EGL init OK và cây không có
  `VQE_NODE_PATH` thì vẽ GPU + present; nếu init/present lỗi hoặc path node thì
  vẽ CPU toàn frame. Mặc định `VQG_BACKEND` không đặt = CPU.
- `vqe_draw.c`/`vqe_font.c`: mọi primitive và glyph blit có nhánh `c->gpu`.
- `tools/ui-kit/nova-ui.c`: biên dịch với `-DNOVA_UI_GLES` để `nv_present()`
  gọi `vqg_gles_blit_frame()` (GPU compose/present canvas); static build mặc
  định không định nghĩa macro này = CPU.
- Album ảnh/kiểm thử host: `tools/gpu/gles_backend_test.c`,
  `vqg_gles_test.c`, `gles_frame_test.c`, `kgsl_vk_probe.c`;
  `tools/gpu/build_probe.sh` (host llvmpipe).
