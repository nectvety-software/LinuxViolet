# QEAF GPU helper process - design

Trạng thái: thiết kế (chưa triển khai). Tiếp nối `docs/gpu/QEAF_CORE_GPU_M0_AUDIT.md`
và kết quả ABI v12 (`CHANGELOG/2026-12-23.md`).

## Vấn đề

`qeaf-run` là binary **musl static**; static musl không hỗ trợ `dlopen`, nên GPU
service v12 không nạp được Turnip (`libvulkan_freedreno.so`). Hai cách:

| Cách | Ưu | Nhược |
|---|---|---|
| A. qeaf-run dynamic musl | Đơn giản nhất về API, dlopen trực tiếp | Đổi toàn bộ runtime của OS sang dynamic; rủi ro cao nếu loader thiếu/lỗi |
| B. GPU helper process dynamic | qeaf-run giữ static; GPU cô lập trong tiến trình riêng; phù hợp mô hình "OS sở hữu GPU" | Thêm protocol IPC + quản lý vòng đời helper |

Khuyến nghị: **B**.

## Kiến trúc helper

```
qeaf-run (static musl)
   |  fork/exec + 2 pipe
   v
/usr/bin/qeaf-gpu-helper (dynamic musl, dlopen Turnip)
   - vkCreateInstance/Device/Queue/Pool (cache)
   - buffer alloc (KGSL), fill, fence, readback
   - trả kết quả qua pipe
```

- Helper build bằng cùng recipe dynamic musl như `vk-probe`/`gles_backend_test`
  (musl loader + libc.so đã có trong initramfs khi `NATIVE_TURNIP=1`).
- Protocol: dòng lệnh ASCII, ví dụ `INFO` → `OK vendor=... api=... drv=... dev=...`,
  `FILL <size> <pattern>` → `OK <first_word>`, `QUIT`.
- qeaf-run giữ cache tiến trình helper sống trong phiên app (spawn khi gọi GPU
  lần đầu, reap khi app kết thúc).
- Bảo mật: helper chỉ nhận lệnh đã xác thực từ qeaf-run (không có quyền app);
  kích thước/pattern được kẹp; không trả con trỏ GPU cho app.

## Các bước triển khai

1. `tools/qeaf/src/qeaf_gpu_helper.c` (dynamic musl, dùng Vulkan như
   `tools/gpu/vk_probe.c`).
2. `tools/qeaf/src/qeaf_gpu_ipc.c` trong runtime: spawn, gửi lệnh, đọc kết quả
   có timeout, reap.
3. `api_gpu_info`/`api_gpu_fill_test` gọi IPC thay vì dlopen trực tiếp.
4. Build helper trong `tools/qeaf/build.sh` (biến thể dynamic) và cài vào
   initramfs khi `NATIVE_TURNIP=1`.
5. Test: chạy `org.vqeaf.gputest` headless, kỳ vọng `V12-FILL rc=0 first=0xdeadbeef`.

## Sau đó

- **WSI/swapchain**: surface Vulkan gắn DRM (`VK_KHR_display` hoặc tự quản lý
  dma-buf + page flip) để present ra panel.
- **Backend GPU cho VQEAFEngine**: nối `backend_gpu.h` vào QEAF GPU API v12
  (app engine dùng chung helper), giữ CPU renderer làm fallback.
