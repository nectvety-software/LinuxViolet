# GPU / GLES backend trên NovaLinux (violet / Adreno 612)

Trạng thái 2026-12-22: **GPU thật đã hoạt động** qua Turnip KGSL (Vulkan) +
Vulkan loader 1.4.363 + Mesa Zink/EGL/GLES2 (aarch64 musl), không cần Alpine
và không cần `drm/msm` GPU. Xem `docs/GPU_ACCELERATION_AUDIT.md`,
`docs/GPU_ACCELERATION_AARCH64.md`, `docs/performance/GPU_ACCELERATION_REPORT.md`.

## Thư mục

- `../../tools/vqgraphies/src/vqg_gles.{c,h}` + `../../tools/vqg/src/`:
  backend GLES2 cho VQE (`VQG_BACKEND=gles`, mặc định CPU/fallback).
- `../../tools/ui-kit/nova-ui.c`: hook `NOVA_UI_GLES` gọi
  `vqg_gles_blit_frame()` trong `nv_present()` (static build mặc định CPU).
- `vqg_gles_test.c`: test/bench VQE 720×1560 (cards, gradient, border, text,
  bar/slider/switch/checkbox/arc/chart, ảnh mask/ARGB/opaque).
- `gles_frame_test.c`: test roundtrip `vqg_gles_blit_frame` (hook nova-ui) +
  hợp đồng fallback CPU.
- `kgsl_vk_probe.c`: probe Turnip KGSL trực tiếp (không loader), clear+copy
  64×64 + đo thời gian.
- `build_vqg_gles.sh`: cross-build các binary test aarch64 musl.
- `stage_gpu_runtime.sh`: stage runtime vào `/root/build/gpu-stage` cho
  `NATIVE_GPU=1 build/build_native_initramfs.sh`.
- `build_probe.sh`, `gles_blit.c`, `gles_backend_test.c`, `bench_qeaf.c`:
  harness host x86_64 llvmpipe cũ (vẫn dùng để phát triển offline).

## Lệnh trên máy

Runtime GPU được đóng trong initramfs (`NATIVE_GPU=1`) hoặc upload vào
`/usr/lib` + firmware LineageOS 23.2 vào `/lib/firmware`:

```sh
VQG_BACKEND=gles /usr/bin/vqg_gles_test --frames 60 --out /tmp/vqe.ppm
VQG_BACKEND=cpu  /usr/bin/vqg_gles_test --frames 60 --out /tmp/vqe-cpu.ppm
VQG_BACKEND=gles /usr/bin/gles_frame_test
/usr/bin/kgsl_vk_probe /usr/lib/libvulkan_freedreno.so 500
```

Kỳ vọng: renderer `zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`;
`gles_frame_test` -> `blit_rc=0 bad_samples=0`; CPU fallback `blit_rc=-1`.
`gles_backend_test` cũng chạy trên Zink (không cần `EGL_PLATFORM` hay
`MESA_LOADER_DRIVER_OVERRIDE`, chỉ cần `VQG_BACKEND=gles`).

## Kết quả nhanh

- VQE GPU 16.1 FPS (62.3 ms) vs CPU 24.9 FPS (40.2 ms) trên cảnh test 720×1560;
  GPU busy avg 28.4% (max 37%), clock 290 MHz, `gpu-usr` 34.4→36.3°C.
- GPU path chậm hơn do per-draw Zink/Turnip + readback; CPU vẫn default/fallback.
- Giới hạn: chưa WSI swapchain trực tiếp DRM, `VQE_NODE_PATH` fallback CPU,
  Rust `native/crates/nova-ui` tối giản vẫn CPU.
