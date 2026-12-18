# Bàn phím hệ thống — một bàn phím cho toàn OS

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.keyboard` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

NovaLinux chỉ có **một** bàn phím hệ thống. Mọi màn hình shell, launcher,
trình duyệt và (qua runtime) ứng dụng QEAF đều dùng chung layout, hình học
và bộ gõ; không màn hình/app nào tự vẽ bàn phím riêng.

## Nguồn sự thật duy nhất

| Thành phần | Vị trí |
|---|---|
| Layout phím (`kb_rows`: trang 0 chữ, trang 1 số/ký tự), hình học (`kb_layout`, `kb_key_box`, `kb_hit`), Telex tiếng Việt (`kb_telex_*`) | `tools/ui-kit/nova-kb.{c,h}` |
| Vẽ cho app dùng nova-ui (launcher, browser C, browser-rs qua `vui`) | `kb_draw()` / `kb_draw_toolbar()` |
| Vẽ cho shell VQE (Wi-Fi, thư mục đổi tên/PIN) | `vq_kb_draw_geo()` trong `tools/shell-vq/screens_chrome.c` — vẽ bằng node VQE theo đúng hình học `kb_key_box`; thư mục không gắn tap-node mà dùng handler toàn cục `kb_hit()` trong `nova-shell-vq.c`, Wi-Fi gắn tap-node theo (row, idx) |
| Overlay bàn phím cho ứng dụng QEAF | `tools/qeaf/src/qeaf_host.c` (`qeaf_host_present` vẽ `kb_draw_toolbar`/`kb_draw` hoặc `kb_clip_draw`; `qeaf_host_ime_touch` xử lý chạm) + `qeaf-run.c` |
| Xin nhập văn bản từ app QEAF (ABI v8) | `qeaf_ime_request/poll/cancel` trong `framework/application_api/qeaf_os_services.h` của VQEAFEngine |

Trước đây Wi-Fi trong shell VQE có bảng phím riêng (`wk_abc`/`wk_num`) và
thư mục dùng `kb_draw()` vẽ thẳng lên DRM — cách vẽ sau bị lớp VQE ghi đè
khi present nên phím không bao giờ hiện trên máy thật. Cả hai nay đã chuyển
về `kb_rows` + `vq_kb_draw_geo` (xác minh trên máy: đổi tên thư mục gõ/xoá/
lưu bình thường).

## Quy ước dùng bàn phím

- **Trang chữ** (mặc định): QWERTY + ký hiệu phụ trên từng phím, Shift,
  phím `123` sang trang số, phím `VI` bật/tắt Telex tiếng Việt, phím Enter
  (✓) kết thúc nhập. **Trang số**: chữ số + ký hiệu + `ABC` quay lại.
- Telex chỉ áp cho trường văn bản thường; trường mật khẩu và số (PIN, IP)
  **không** áp Telex.
- Chiều cao một hàng phím 50 dp, bốn hàng, chạm vào vùng phím qua
  `kb_hit()` (chung hit-test với lúc vẽ nên phím không bao giờ lệch).
- Các keypad dạng bàn phím số riêng cho PIN khoá máy/thư mục là keypad
  xác thực, không phải bàn phím nhập liệu; chúng dùng trang số của cùng
  một layout khi cần.

## Prompt cho VQEAFEngine (không tự vẽ bàn phím)

Canonical prompt nằm ở VQEAFEngine: `docs/KEYBOARD_PROMPT.md`. Tóm tắt:

- Thêm `qeaf_ime_request/poll/cancel` (loại TEXT/NUMERIC/PASSWORD) vào
  `qeaf_api.h` ở lần tăng ABI tiếp theo, giữ nguyên ABI v6 cho chữ ký cũ.
- Runtime Linux của QEAF mở bàn phím hệ thống (hình học nova-kb) dạng
  overlay khi app yêu cầu; host preview trả "không mở được" để app degrade
  nhẹ nhàng thay vì vẽ phím giả.
- App QEAF không tự định nghĩa layout phím/Telex; thanh công cụ soạn thảo
  riêng (mũi tên, Undo…) được giữ phía trên bàn phím hệ thống.
- Ví dụ Code Editor (`examples/codeeditor-qeapp/src/qeaf_keyboard.h`) là
  trường hợp cần chuyển đổi theo prompt trên.

## Clipboard và cỡ chữ (cùng hạ tầng hệ thống)

- Mọi app dùng chung clipboard hệ thống nhiều mục (`docs/clipboard.md`,
  `tools/ui-kit/nova-clipboard.{c,h}`): nhấn giữ để hiện menu Sao chép/Dán
  ở Files (tệp/thư mục/ảnh), editor (văn bản), trình đọc và ảnh; browser
  C/Rust ghi văn bản, liên kết và ảnh vào cùng kho. Không app nào tự giữ
  clipboard riêng trong bộ nhớ — trạng thái nằm ở
  `/opt/state/clipboard.d`, sống qua app-switch và reboot.
- Cỡ chữ hệ thống ở Cài đặt → Trợ năng (`/opt/state/font_scale`, phần
  trăm): `nv_text`/`nv_textw` (nova-ui) và `shell_font` (shell VQE) tự
  nhân theo mức này; app không hard-code cỡ chữ riêng ngoài các mức
  geometry quen thuộc. Chi tiết ở `docs/clipboard.md` § Cỡ chữ hệ thống.

## Giới hạn đã biết

- Ứng dụng QEAF chạy foreground nhận bàn phím qua overlay cục bộ của
  `qeaf-run` (`qeaf_host.c`: `qeaf_ime_request/poll/cancel` dùng đúng
  `nova-kb`, có nút Clipboard cho TEXT). Shell VQE không phục vụ socket
  `/run/nova-ime.sock`; các app cũ gọi socket đó tự degrade, app mới dùng
  API ABI v8 `qeaf_ime_*` trong `qeaf_os_services.h`.
- Bàn phím không có hàng gợi ý từ/emoji dùng được trên shell VQE: phím
  emoji/globe bị bỏ qua ở các màn nhập liệu của shell.
