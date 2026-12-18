# Khởi động ứng dụng không màn hình trắng

Tài liệu này mô tả cơ chế chống màn hình trắng khi mở ứng dụng trên NovaLinux
(violet) cho cả ứng dụng hệ thống (C/Rust) và mọi ứng dụng/game QEAF.

## 1. Nguyên nhân màn hình trắng vài giây

1. `nova-ui` khi khởi tạo DRM (`drm_init`) chủ động memset cả hai page scanout
   thành **trắng** để chờ frame đầu tiên của app.
2. Shell VQE phát hoạt ảnh mở app dưới dạng tấm thẻ **trắng** 320 ms rồi mới
   spawn app.
3. Các app hệ thống gọi `nv_ui_init()` rồi mới quét thư mục / giải mã ảnh
   thumbnail / mở camera / đọc dữ liệu… trước khi gọi `draw()` và `nv_present()`
   lần đầu. Trong khoảng đó scanout vẫn là nền trắng.
4. `qeaf-run` chỉ gọi `nv_ui_init()` **sau** khi `qen_load()` module và gọi
   `create()/start()` trước khi `qeaf_host_present()` lần đầu; các app QEAF
   cũ vẽ toàn bộ UI trong `start()` (hoặc decode font/asset nặng) nên màn hình
   đứng trắng cho tới khi `start()` trả về.

## 2. Nền khởi động & splash dùng chung trong `nova-ui`

### Prefill theo theme

`drm_init()` / `fbdev_init()` trong `tools/ui-kit/nova-ui.c` giờ prefill scan
buffer (kể cả buffer xoay `lmem`) bằng `nv_theme_state.bg` thay vì trắng. Shell
launch card trong `tools/shell-vq/nova-shell-vq.c` cũng dùng đúng màu nền theme
(`0x0f1317` tối / `0xf4f6f7` sáng), nên chuyển cảnh `Home → animation → app`
liền mạch và không còn chớp trắng.

### `nv_splash_draw()`

```c
/* nova-ui.h */
void nv_splash_draw(const char *title, const char *subtitle,
                    unsigned icon_cp, int percent);
```

- Vẽ ngay vào framebuffer hiện tại rồi gọi `nv_present()` (kèm Home Indicator
  overlay và volume HUD của OS): nền `NV_BG`, badge bo tròn màu accent (icon
  Material `icon_cp`, hoặc chữ `N` khi `icon_cp == 0`), tiêu đề, phụ đề và
  thanh tiến trình `percent` 0..100.
- Chỉ dùng primitive rẻ + font đã cache; tự co cỡ tiêu đề/phụ đề theo bề ngang
  màn hình. Trên host render thử mất **15,3 ms**; trên CPU điện thoại thật
  (static aarch64, `out/test_splash_a64`) mất **9,1 ms**, góc nền đúng
  `0x0f1317`.
- Dùng chung API này cho app C, `qeaf-run`, và qua FFI `browser_ui::splash()`
  cho app Rust (`tools/browser-rs/native/vui.c` + `browser-ui/src/lib.rs`).

## 3. Ứng dụng hệ thống

- **Gọi splash trước việc nặng:** Files, Music, Gallery, Camera, Browser C dự
  phòng, Calendar, Weather, Wallpaper, Nova AI, Nova IoT gọi `nv_splash_draw()`
  ngay sau khi tính layout (`nv_ui_init()` + `ui_u`/`margin`/`sbh`) và trước
  `load_state/scan_all/rescan/weather_load/ai_agent_new…`.
- **Tải thumbnail dần (không chặn frame đầu):**
  - `Files` (`tools/files/main.c`): `thumb_for()` chỉ tra cache; ảnh/icon
    `.qeapp` chưa có được đưa vào hàng đợi `thumb_q` (64 mục, tăng cache lên 16
    slot). Vòng lặp chính gọi `thumb_load_one()` mỗi lần rảnh (tối đa 16 ms/lần)
    rồi `draw()` lại; nếu đổi thư mục thì xoá hàng đợi cũ.
  - `Gallery` (`tools/gallery/main.c`): lưới vẽ placeholder + icon ngay, hàng
    đợi `thumb_q` (96 mục) giải mã 1 ảnh mỗi tick rảnh, có đánh dấu `failed`
    để không thử lại ảnh lỗi.
  - `Wallpaper` (`tools/wallpaper/main.c`): danh sách hiện tile màu + icon
    ngay, `thumb_load_one()` giải mã dần từng ảnh trong hàng đợi; cache có
    `failed` để bỏ qua ảnh hỏng.
- **Rust:** `nova-browser` gọi `ui::splash("Trình duyệt", …)` ngay sau
  `ui::init()` trước khi dựng `App`/kết nối Chromium (splash thương hiệu
  `views::draw_splash` tiếp tục hiển thị khi Chromium boot);
  `nova-music-player` và `nova-video` gọi `browser_ui::splash()` ngay sau khi
  lấy display, trước khi quét playlist / `MusicPlayer::play` /
  `VideoPlayer::open`.
- **Camera:** splash hiện trước `rescan()` (mở V4L2 và start stream), nên
  người dùng thấy splash thay vì chờ trắng khi webcam USB chưa sẵn sàng.

## 4. Runtime QEAF tổng quát (`qeaf-run`)

- `tools/qeaf/src/qeaf-run.c` lấy tên hiển thị từ `manifest.json` (`name`,
  fallback tên thư mục), gọi `nv_ui_init()` + xoay ngang (nếu cần) **trước**
  `qen_load()`, rồi vẽ splash `"Đang tải ứng dụng…"` 12% và `"Đang khởi
  động…"` 42% trước `create()/start()`.
- `tools/qeaf/src/qeaf_host.c` thêm cờ `g_has_frame` (bật khi `cfill` hoặc
  `api_blit_pixels` thực sự vẽ) và API `qeaf_host_has_frame()`. Runtime giữ
  splash OS cho tới khi app có frame đầu tiên thật; khi app đã vẽ mới gọi
  `qeaf_host_present()`. Các app/game cũ chậm vẫn không còn màn hình trắng,
  app mới theo mô hình splash-first sẽ thay splash bằng UI hoàn thiện dần.
- Mọi lỗi sớm sau khi đã lấy display (`qen_load`, manifest ABI mismatch,
  thiếu export, `create() == NULL`) đều gọi `close_display()` để trả DRM/khôi
  phục rotation trước khi thoát.
- Hợp đồng cho app/game QEAF mới (theo
  `VQEAFEngine/ai/prompts/app-splash-incremental-render-prompt.md`): frame đầu
  ≤100 ms (mục tiêu ≤50 ms) chỉ splash primitive; công việc nặng chia bước
  trong `on_tick` ngân sách ≤16/33 ms dùng `now_ms()`, ABI v7+, cache kết quả
  đo/font/asset, dirty-rect thay vì vẽ lại toàn màn hình.

## 5. Kiểm thử

- Host renderer (`out/test_splash_a64` build từ harness gọi trực tiếp
  `nv_splash_draw`): `splash_ms=15.3 corner=0f1317 bg=0f1317`; ảnh
  `out/splash-preview.png` hiển thị badge, tiêu đề “Tệp”, phụ đề và progress
  bar trên nền tối.
- Trên CPU máy thật (static aarch64): `splash_ms=9.1 corner=0f1317
  bg=0f1317`.
- `bash tools/shell/preview.sh` rc=0; `bash tools/files/preview.sh` rc=0;
  `bash tools/qeaf/build.sh` rc=0; QEAF host test v6/v7 đạt
  (`ABI7_OK`, `ABI7_PERMISSION_OK`), dừng ABI8 do manifest mẫu SDK trỏ
  `native/arm64/app.qen` từ trước (không liên quan thay đổi này).
- Trên máy thật: `QEAF_HEADLESS=1 QEAF_TEST_TICKS=2 QEAF_SNAPSHOT=… /usr/bin/qeaf-run
  /opt/apps/org.vqeaf.codeeditor` rc=0, snapshot 3.369.616 B; splash render
  trên CPU máy thật 9,1 ms (không chiếm DRM vì dùng framebuffer tĩnh trong test).
- VQEAFEngine `test_vqe_packages.py` **22/22 OK**; `vqe_os.py pack` 12 gói
  (11 component + bundle), `verify` OK.
- **Chưa test:** chưa bấm mở app bằng cảm ứng trên shell inode mới trong lúc
  người dùng đang dùng Camera (không kill app/không chiếm màn hình); sau khi
  restart/reboot/flash cần kiểm tra trực quan trình tự: launch card tối → splash
  → UI app; QEAF cũ hiện splash OS tới frame app đầu tiên.
