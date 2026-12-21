# GUI host cho shell VQE (máy ảo để test)

Mục đích: chạy shell VQE trên PC trong một cửa sổ tương tác để test giao diện
trước khi chuyển sang máy thật, không cần GPU/DRM.

## 1. Cách chạy

Trên WSL/Ubuntu có SDL2 và một display (WSLg, X11 hoặc Wayland):

```sh
sudo apt install libsdl2-dev
cd /mnt/d/os-system/LinuxViolet
SDL=1 bash tools/shell/preview.sh
```

Cửa sổ 540×1170 (scale 1/2 của 1080×2340) hiện giao diện shell:

- **Chuột trái** = chạm: nhấn giữ >500 ms → long press; kéo → drag; nhả →
  tap/drop đúng như cảm ứng.
- **Phím** được chuyển thành sự kiện key của shell; **Esc** để thoát.
- Đóng cửa sổ để thoát.

Không có display (agent/headless) vẫn kiểm tra được build:

```sh
SDL=1 SDL_VIDEODRIVER=dummy NOVA_SDL_AUTOCLOSE_MS=3000 \
    bash tools/shell/preview.sh
```

## 2. Cơ chế

- `tools/shell/host_sdl.c` (mới) thay `nv_present/nv_poll/nv_wait` của host
  shim bằng SDL2: framebuffer 1080×2340 được upload vào streaming texture,
  mouse/keyboard dịch thành `NV_EV_DOWN/LONG/DRAG/TAP/DROP/KEY/KEYUP`.
- Chỉ build khi có `-DNOVA_HOST_SDL` (đặt bởi `SDL=1`); bản preview PPM bình
  thường không bị ảnh hưởng.
- Long press dùng timer 500 ms giống `NV_LONG_MS` của thiết bị.

## 3. Giới hạn

- Đây là mô phỏng host x86_64: không đo hiệu năng GPU/Adreno, không thay thế
  test máy thật.
- Cần SDL2 dev trên máy host; WSLg chỉ có trên Windows 11 có WSLg.
- Cảm ứng đa điểm và xoay màn hình chưa mô phỏng đầy đủ.
