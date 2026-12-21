# GPU / GLES backend development harness

Mục tiêu: phát triển **backend GLES cho VQE** (vẽ canvas RGB565 bằng GPU thay
cho blit CPU) mà không cần GPU thật trên điện thoại.

## 1. Hiện trạng

- `gles_blit.c`: probe EGL/GLES2 hoàn chỉnh - upload canvas RGB565
  (`GL_UNSIGNED_SHORT_5_6_5`) làm texture, vẽ một quad fullscreen bằng shader
  tối giản, đọc lại bằng `glReadPixels` ra PPM. Đây đúng là hình dạng backend
  tương lai: VQE vẫn tạo canvas RGB565, backend chỉ thay bước blit.
- `build_probe.sh`: build + chạy trên host, gồm cả backend `vqg_gles.c`
  (`-DVQG_ENABLE_GLES`) và kiểm tra hợp đồng fallback CPU.

Đã chạy trên WSL (Mesa 26.2.4, llvmpipe LLVM 22):

```
GL_RENDERER llvmpipe (LLVM 22.1.2, 256 bits)
GL_VERSION  OpenGL ES 3.2 Mesa 26.2.4
wrote out/gpu/gles-probe.ppm (1122600 non-black pixels)
sha256 da32e8ef77e1bfbcefb539bfa1daf007f01924a90707e10d9e902b92dcfdb59b
```

Phụ thuộc host: `libegl1-mesa-dev libgles2-mesa-dev libgl1-mesa-dri`.

## 2. Về "Mesa freedreno trên QEMU"

- **Freedreno/Turnip là driver cho Adreno thật**, giao tiếp qua `drm/msm` GPU.
  QEMU **không mô phỏng Adreno**: `virtio-gpu` của QEMU dùng **virgl**
  (Gallium virgl), không phải freedreno. Không có cách chạy freedreno trong
  QEMU mà không có GPU Adreno.
- Vì vậy môi trường phát triển backend là:
  - **Host x86_64 + llvmpipe/swrast** (nhanh, đã chạy) để viết/test logic GLES.
  - **Cross-build aarch64** để chắc code biên dịch cho điện thoại (cần Mesa
    dev libs aarch64 - chưa có trong sysroot hiện tại).
  - **QEMU aarch64 + AAVMF + virtio-gpu (virgl)** chỉ khi cần kiểm tra EGL/GBM
    trên kiến trúc ARM (tuỳ chọn, cần cài `qemu-system-arm` + `edk2-aarch64`).
- Trên violet, EGL không thể chạy vì KGSL không có driver Mesa - xem
  `docs/GPU_ACCELERATION_AUDIT.md`. Harness này để phát triển trước, không
  tuyên bố GPU đã chạy trên máy.

## 3. Kế hoạch tích hợp VQE

Điểm nối: `tools/vqgraphies/engine/vqe_display.c` (`vqe_display_refresh()` đang
blit canvas ra DRM dumb buffer). Backend GLES sẽ:

1. Tạo EGL display/context trên GBM (khi có) hoặc pbuffer (dev).
2. Upload `vqe_canvas_t` (RGB565) thành texture mỗi frame (hoặc dirty rect).
3. Vẽ quad vào FBO/back buffer, `eglSwapBuffers` hoặc blit vào scanout.
4. Fallback CPU y nguyên nếu `eglInitialize`/config/shader thất bại.

File dự kiến: `tools/vqgraphies/src/vqg_gles.c` + `vqg_gles.h`, chọn backend
bằng biến runtime (`VQG_BACKEND=gles|cpu`) để giữ CPU làm mặc định.

## 4. Lệnh

```sh
bash tools/gpu/build_probe.sh        # build + chạy probe trên host
EGL_PLATFORM=surfaceless out/gpu/gles_blit out/gpu/probe.ppm
```

## 5. Giới hạn

- Chưa có EGL/GLES headers cho sysroot aarch64 → chưa cross-build.
- Chưa có GBM/DRM integration; probe đang dùng pbuffer.
- Không có Adreno giả lập; mọi test GPU thật cần driver kernel phù hợp.
