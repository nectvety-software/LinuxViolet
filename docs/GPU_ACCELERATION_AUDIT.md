# GPU Acceleration - audit Adreno 612 trên NovaLinux

Ngày: 2026-12-22. Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Adreno 612
(a6xx), kernel Linux 4.14 (vendor Qualcomm).

Kết luận: **Adreno 612 đã chạy thật** qua Turnip Vulkan KGSL + Vulkan loader
1.4.363 + Mesa Zink/EGL/GLES2 (aarch64 musl), đã kiểm tra trên điện thoại.
CPU renderer vẫn là mặc định và fallback. Bản audit 2026-12-21 kết luận
"không thể" vì bỏ sót backend **KGSL của Turnip** (Mesa 26.3.2) và sai khác
firmware giữa vendor MIUI cũ với vendor LineageOS 23.2.

## 1. Hardware / kernel / firmware

| Thành phần | Trạng thái | Bằng chứng |
|---|---|---|
| KGSL (Adreno downstream) | Có, hỗ trợ A612 | `CONFIG_QCOM_KGSL=y`, `CONFIG_QCOM_KGSL_IOMMU=y`; `/dev/kgsl-3d0`; `gpu_model=Adreno612v1` |
| GPULIST A612 | Có | `adreno-gpulist.h`: `sqefw_name=a630_sqe.fw`, `zap_name=a612_zap`, `gpmufw_name=a612_rgmu.bin`, `gmem_size=128K+4K`, Adreno 6.1.2, 64-bit |
| KGSL IOMMU | Có | `qcom,kgsl-smmu-v2`; `gfx3d_user`/`gfx3d_secure`; SMMU fault handler hoạt động |
| DRM/MSM | Chỉ display | `/dev/dri/card0`, `/dev/dri/renderD128`; kernel 4.14 không có `msm_gpu`/a6xx DRM |
| GPU tần số | 845/745/700/550/435/290 MHz | `/sys/class/kgsl/kgsl-3d0/freq_table_mhz` |
| GPU thermal | `gpu-usr`, `gpu-step`, `gpu-lowf` | `/sys/class/thermal/thermal_zone{26,35,54}` |
| Firmware MIUI cũ | **Không khớp** | `a630_sqe.fw` 31792 B, sha256 `a1562943...`; `a612_zap.elf` `a96583ca...` |
| Firmware LineageOS 23.2 | **Dùng cho kernel này** | `a630_sqe.fw` 32136 B, sha256 `36298bd5...`; `a612_zap.elf` `ed92b6f1...`; `a612_rgmu.bin`, zap `.b00/.b01/.b02/.mdt` giống nhau |

## 2. Các lỗi đã gặp và nguyên nhân

1. **CP page fault khi mở `/dev/kgsl-3d0`** với firmware MIUI cũ:
   `GPU PAGE FAULT addr=FC687000 (...) write permission fault`, `FAULTING
   BLOCK: CP`, `rb=0 pos=F/F`, `CP initialization failed to idle`. Ringbuffer
   dump cho thấy CP chạy `CP_ME_INIT` rồi `CP_WHERE_AM_I` ghi RPTR vào scratch
   `0xFC687000`; SQE cũ không tương thích kernel/đoạn CP init. Thay firmware
   từ `vendor.img` LineageOS 23.2 (`a630_sqe.fw` + `a612_zap.*`) sau reboot thì
   GPU khởi động sạch.
2. **Mesa Turnip KGSL**: Mesa 26.3.2 `freedreno-kmds=kgsl` dùng
   `src/freedreno/vulkan/tu_knl_kgsl.cc` (IOCTL KGSL GPUMEM/DRAWCTXT/GPU_COMMAND,
   timestamp sync). Gallium `freedreno` không hỗ trợ KGSL; đường OpenGL ES
   đúng là **Zink (Gallium) + Turnip (Vulkan) + Vulkan loader**.
3. **Mesa tắt libdrm khi thấy KGSL**: `-Dfreedreno-kmds=kgsl` làm Meson đặt
   `system_has_kms_drm=false`, nên `HAVE_LIBDRM` không được định nghĩa và
   `dri2_init_screen()` rỗng (`egl: failed to create dri2 screen`). Đã patch
   cục bộ Mesa `meson.build` giữ `system_has_kms_drm=true`; EGL surfaceless
   dùng render node `/dev/dri/renderD128` để nạp DRI screen Zink.
4. **Vulkan loader**: cần `libvulkan.so.1` cho Zink và app Vulkan; dựng
   Khronos Vulkan-Loader 1.4.363 (khớp Vulkan headers 363) cho aarch64 musl.
5. **Không có `drm/msm` GPU**: không cần port kernel; KGSL đáp ứng đủ Turnip.

## 3. Kết quả build (aarch64 musl, không Alpine)

| Artifact | Kích thước | Ghi chú |
|---|---:|---|
| `libvulkan_freedreno.so` (Turnip KGSL) | 14.358.704 B (stripped) | chỉ NEEDED `libc.so`, `libdrm.so.2` |
| `libvulkan.so.1.4.363` | 530.352 B | Khronos loader, SONAME `libvulkan.so.1` |
| `libEGL.so.1.0.0` | 299.344 B | Mesa Zink EGL surfaceless |
| `libGLESv2.so.2.0.0` | 61.280 B | Mesa GLES2/3 dispatch |
| `libgallium-26.3.2.so` | 18.734.552 B (stripped) | Zink + NIR/GLSL/compiler + zlib |
| `libdrm.so.2.134.0` | 365.504 B | libdrm 2.4.134 |
| `freedreno_icd.aarch64.json` | 137 B | trỏ `/usr/lib/libvulkan_freedreno.so`, api 1.4.363 |

## 4. Kiểm thử trên máy thật (Redmi Note 7 Pro)

- Direct Turnip probe (`kgsl_vk_probe`, 64×64 clear+copy): `pixel_check=PASS`
  pixels `ff 40 80 ff`; 500 iteration `avg_wait_ms=0.096`, `fps=10390.4`
  (workload nhỏ trong bộ nhớ, không phải FPS hiển thị).
- EGL/GLES: `gles_backend_test` renderer = `zink Vulkan 1.3(Turnip Adreno (TM)
  612 (MESA_TURNIP))`, `non_black=1123200`.
- VQE GPU backend: `vqg_gles_test` CPU vs GPU đều `nonblack=1123188`; ảnh GPU
  lệch CPU 0.854% pixel (>8/255), mean_abs 0.366, trực quan khớp (khử răng cưa
  + gradient làm tròn). CPU 24.9 FPS (avg 40.213 ms); GPU 16.1 FPS (avg 62.297
  ms) — GPU chậm hơn trên 2D primitive nhỏ do chi phí per-draw Zink/Turnip +
  readback FBO, nên CPU vẫn là mặc định/fallback.
- Tài nguyên GPU khi chạy `vqg_gles_test` 120 frame: `gpu_busy_percentage`
  trung bình 28.4% (max 37%), `cur_freq`/`gpuclk` 290 MHz (bảng có tới 845 MHz),
  `gpu-usr` 34.4 → 36.3°C. CPU baseline: busy ~0%, nhiệt 33.8–34.7°C.
- `gles_frame_test` (hook GPU present của nova-ui): GPU `bad_samples=0`; CPU
  fallback `blit_rc=-1` giữ nguyên pixel.

## 5. Tích hợp

- Firmware LineageOS 23.2 (`a612_*`, `a630_sqe.fw`) trong
  `rootfs-overlay/lib/firmware/`.
- Runtime GPU trong initramfs khi `NATIVE_GPU=1`:
  `/usr/lib/{libEGL,libGLESv2,libgallium,libvulkan,libvulkan_freedreno,libdrm}`,
  symlink SONAME, `/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json`, và
  binary test `/usr/bin/{vqg_gles_test,gles_frame_test,kgsl_vk_probe}`.
- VQE (`tools/vqgraphies` + `tools/vqg`) có backend `vqg_gles` chọn bằng
  `VQG_BACKEND=gles`; mặc định `cpu`, tự fallback CPU nếu EGL init/present lỗi.
- Nova UI C kit (`tools/ui-kit/nova-ui.c`) có `NOVA_UI_GLES` gọi
  `vqg_gles_blit_frame()` trong `nv_present()`; bản static mặc định vẫn CPU.
- Ảnh boot dựng sẵn: `out/boot-nova-native-gpu.img` sha256
  `30096bb0f20d04013767d0f10e43fe9f03c4526e2b387e6b18b8e60dfc5dce1c`
  (46.518.272 B, initramfs sha `2b6b9430...`, `boot_verify=OK`). Chưa flash
  trong phiên này; test trên máy thật thực hiện qua upload `/usr/lib` + firmware.

## 6. Giới hạn còn lại

- Chưa có Vulkan WSI/swapchain trực tiếp ra DRM; backend đọc lại FBO vào canvas
  (`glReadPixels`). Tối ưu tiếp: batch VBO, glyph atlas, tránh readback.
- `VQE_NODE_PATH` chưa có shader GPU: frame có path node tự fallback CPU.
- Rust `native/crates/nova-ui` (fallback tối giản, static musl) vẫn CPU.
- Không có blob Qualcomm/Bionic; không dùng Alpine; kernel giữ nguyên.

## 7. Turnip-KGSL: đường Vulkan khả thi (2026-12-22)

Kết luận "BLOCKED" ở trên dựa trên **Freedreno Gallium**; Mesa còn **Turnip
(Vulkan)**:

- Mesa 26.3.2 có backend KGSL cho Turnip (`src/freedreno/vulkan/tu_knl_kgsl.cc`
  + `msm_kgsl.h`; option `-Dfreedreno-kmds=kgsl`). Gallium KGSL thì không còn
  kế hoạch - upstream khuyến nghị **zink + Turnip**.
- **Cross-build thành công** Turnip-KGSL cho aarch64 musl (883/883,
  `libvulkan_freedreno.so` 70 MB chưa strip; zlib tự build). Script:
  `build/build_mesa_turnip_kgsl.sh`.
- **ABI khớp**: `kgsl_gpu_command` 64/64, `kgsl_command_object` 32/32,
  `gpuaddr`@8, `size`@16, `offset`@0, `id`@28, `flags`@24; `gpumem_alloc_id`
  48/48, `gpuobj_alloc` 48/48 - kernel 4.14 và header Mesa giống hệt.
- Trong 11 ioctl chỉ có ở header Mesa, Turnip **chỉ dùng 2** và không bắt
  buộc: `GPUMEM_BIND_RANGES` (sparse) và `GPU_AUX_COMMAND` (bind sparse).

**Quyết định: không patch Turnip, không patch kernel** cho đường render
thường. Còn lại để chạy thật: Vulkan loader + ICD JSON, WSI adapter sang DRM
display, zink cho GLES, test trên máy. Chưa verified on hardware.
