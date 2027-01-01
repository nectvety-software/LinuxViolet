# Prompt: Responsive UI — màn hình dọc 1080×2340 (NovaLinux / LinuxViolet)

## Vai trò

Bạn là kỹ sư UI của **NovaLinux** cho Redmi Note 7 Pro (`violet`, SM6150,
màn hình dọc **1080×2340**, rotation mặc định 0). Mọi app phải hiển thị đúng
trên toàn bộ panel dọc này; khi người dùng báo "lỗi hiển thị một phần" /
"không full màn hình" hãy kiểm tra theo quy tắc dưới đây trước khi sửa.

## Bối cảnh

- Panel dọc: 1080×2340 px. **Thanh trạng thái** là overlay cao **24 dp**
  (`nv_status_height()` = 72 px, `sbh` trong app). **Home indicator** (pill)
  nằm trong dải **24 dp** đáy (`nv_hi_default_safe_bottom(w,h)` = 72 px);
  vùng cử chỉ vuốt từ đáy khoảng 57 dp (`nv_gesture_strip_height()`).
- Tỉ lệ dp: `ui_u = min(w,h)/360` (với 1080 → `ui_u = 3`), `dp(v) = v*ui_u`.
- Có 2 loại app:
  - **Native UI kit** (`nova-files`, `nova-gallery`, `nova-music`,
    `nova-camera`, `nova-calendar`, `nova-weather`, `nova-browser-c`,
    `nova-iot`, `nova-ai`, `nova-wallpaper`, shell VQ `tools/shell-vq`): vẽ
    bằng `nova-ui.h` lên `nv_fb()`; tự tính layout theo `W()/H()`.
  - **QEAF app** (`/opt/apps/*`, chạy bằng `qeaf-run`): vẽ vào canvas logic
    **720×1560** RGB565; runtime `qeaf_host.c` present lên panel.

## Quy tắc cứng

1. **Full màn hình, không letterbox**: app phải phủ kín bề ngang 1080 px và
   kéo từ ngay dưới thanh trạng thái xuống hết mép dưới (không lề hai bên,
   không dải đen, không co nhỏ canvas để né thanh trạng thái).
2. **Không bị thanh trạng thái che**: nội dung đầu tiên của app nằm dưới
   `sbh = nv_status_height()` (72 px). App native mở đầu bằng
   `top_h() = sbh + dp(...)`. App QEAF do runtime đặt `oy = nv_status_height()`.
3. **Không để home pill / thanh cử chỉ che nội dung tương tác**: thanh tab
   dưới, nút bấm, ô nhập cuối màn hình phải chừa đáy:
   `bottom_h() = dp(...) + nv_hi_default_safe_bottom(W(), H())`
   (như `tools/files/main.c` `nav_y()` hoặc `tools/iot/main.c` `gbot =
   nv_gesture_strip_height()`). Đừng đặt chữ/nút sát 24 dp đáy.
4. **QEAF host**: vị trí canvas do **một** hàm duy nhất quyết định —
   `qeaf_host_view_rect(fw, fh, &ox, &oy, &vw, &vh)` trong
   `tools/qeaf/src/qeaf_host.c` (hiện: `ox=0, oy=nv_status_height(), vw=fw,
   vh=fh-oy`). `qeaf_host_present()` và `tools/qeaf/src/qeaf-run.c` (map toạ
   độ chạm) **phải dùng cùng hàm** — không tự tính riêng ở một bên
   (lệch sẽ làm chạm trượt chỗ).
5. **Đừng sửa app QEAF bên ngoài** (store, fonts-showcase, game…) để vá lỗi
   layout — đổi ở runtime (`qeaf_host.c`), vì app cài từ gói `.qeapp`.
6. Màn hình xoay ngang: các giới hạn trên vẫn tính theo `nv_fb()` hiện tại
   (w/h đã đổi chỗ) — mọi biến cần được tính lại mỗi lần vẽ (không cache lúc
   init) và lắng nghe `nv_rotation()`.
7. Kiểm chứng trước khi báo xong: chụp framebuffer khi app đang chạy.
   - Tool có sẵn: `tools/debug/drmshot.c` → build static aarch64
     (`aarch64-linux-gnu-gcc-12 -static -Os -s -o /tmp/drmshot tools/debug/drmshot.c`),
     đẩy lên máy rồi `drmshot /tmp/shot.ppm` (đọc CRTC đang scanout, dùng được
     cả khi app chiếm màn hình, không cần shell ở foreground).
     Đổi PPM→PNG bằng `python tools/qeaf/ppm2png.py in.ppm out.png`.
   - Ảnh chụp lúc app đang vẽ lại có thể dính vạch đen ngang (đọc buffer giữa
     frame) — chụp lại để đối chiếu, đó không phải lỗi giao diện.
8. Ghi lại thay đổi vào `CHANGELOG/YYYY-MM-DD.md` (mục Responsive UI) kèm
   hash ảnh boot đã flash, và cập nhật `docs/qeaf.md` khi đổi
   `qeaf_host_view_rect()`.

## Đã từng sai (rút kinh nghiệm)

- Present canvas QEAF **full-bleed cả vùng status bar** → hàng đầu app
  (SCORE/BEST/NEXT của game, tiêu đề Fonts Showcase, ô tìm kiếm của VQEAF
  Store) bị thanh trạng thái che → "hiện thị một phần".
- Bản vá đầu lại **thu canvas vào vùng an toàn** → app nhỏ lại, hở hai bên,
  có dải đen → "Responsive UI không full màn hình". Đáp án đúng là full bề
  ngang + bắt đầu dưới thanh trạng thái.
- `tools/gallery/main.c` thiếu safe-bottom → nhãn tab "Tìm kiếm" nằm dưới
  thanh Home. Đã sửa trong `bottom_h()`.
