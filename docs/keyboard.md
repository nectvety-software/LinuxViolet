# Bàn phím hệ thống — một bàn phím cho toàn OS

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.keyboard` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

NovaLinux chỉ có **một** bàn phím hệ thống. Mọi màn hình shell, launcher,
trình duyệt và (qua runtime) ứng dụng QEAF đều dùng chung layout, hình học
và bộ gõ; không màn hình/app nào tự vẽ bàn phím riêng.

## Nguồn sự thật duy nhất

| Thành phần | Vị trí |
|---|---|
| Layout phím (`kb_rows`: trang 0 chữ, trang 1 số/ký tự), hình học (`kb_layout`, `kb_key_box`, `kb_hit`), Telex tiếng Việt (`kb_telex_*`) | `tools/ui-kit/nova-kb.{c,h}` |
| Vẽ cho app dùng nova-ui (launcher, browser C, music/video player qua `vui`) | `kb_draw()` / `kb_draw_toolbar()` — chữ Roboto lớn hơn (số 5×, chữ 4×, ký hiệu phụ 2×), nút DEL/GO/SHIFT dùng font Material Icons qua `nv_icon` |
| Nhập bằng giọng nói (mic trên thanh công cụ, tool index 6) | `tools/ui-kit/nova-kb-voice.h` (client header-only) + `tools/keyboard-voice/main.c` → `/usr/bin/nova-kb-voice` |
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
- Cỡ chữ trên phím đã tăng cho dễ nhìn: trang chữ dùng Roboto 4× (64 px
  trên 1080×2340) kèm số/ký hiệu phụ 2× (32 px); trang số dùng 5×
  (80 px); nhãn `123`/`ABC`/`VI`/`EN` tự co theo bề rộng phím. Các nút
  điều khiển dùng **font Material Icons**: DEL (`backspace` `U+E14A`), GO
  (`check` `U+E5CA`), SHIFT (`arrow_upward` `U+E5D8`), emoji/gallery
  (`U+E413`), globe (`language` `U+E894`) — không còn chữ `DEL`/`GO`/
  `SHIFT` thô. Shell VQE dùng icon font qua `vq_icon`/`shell_icon_cp`.

## Nhập bằng giọng nói (mic trên bàn phím)

- Nút **mic** trên thanh công cụ (tool index 6 trong `nova-kb`, pill
  **Giọng nói** cạnh **Clipboard** ở shell VQE) bật/tắt nhập liệu bằng
  giọng nói cho ô đang nhập; không chặn UI.
- Luồng: `nova-kb-voice` (static aarch64, `tools/keyboard-voice/main.c`) →
  `/usr/bin/nova-audio-route mic` (WCD937x AMIC1 → ADC1 → DEC0 →
  MultiMedia1, cùng driver stack `drv-audio` với Nova AI) →
  `/usr/bin/arecord -D hw:0,0 -f S16_LE -r 16000 -c 1 -t wav` →
  `/usr/bin/whisper-cli -m /opt/model/ggml-base-q5_1.bin -l vi -nt -np …`
  → văn bản UTF-8. Mô hình lấy theo `NOVA_KB_VOICE_MODEL` /
  `NOVA_AI_STT_MODEL` / `/opt/state/ai_stt_model` / base-q5_1 / tiny-q5_1.
- Trạng thái nằm ở `/tmp/nova-kb-voice/` (`state`: `listening` →
  `transcribing` → `done`/`error`, `msg`, `text`, `stop`, `cancel`); client
  header `nova-kb-voice.h` có `kb_voice_toggle()`, `kb_voice_ui_state()`,
  `kb_voice_poll()`, `kb_voice_cancel()`. App poll trong vòng lặp chính và
  chèn `text` vào ô đang nhập; mic đổi sang icon `stop`/màu đỏ khi đang
  nghe, `graphic_eq` khi nhận dạng.
- Đã nối cho: IoT (console/add), Files (sửa văn bản + ô nhập), Browser C
  (thanh địa chỉ), Nova AI (ô tin nhắn), QEAF runtime IME (`qeaf_host.c`
  cho mọi app QEAF dùng `qeaf_ime_request`, chỉ TEXT), shell VQE (đổi tên
  thư mục/Wi-Fi trường chữ; mật khẩu/PIN và ô số từ chối mic kèm toast).
- Override cho test/host: `NOVA_KB_VOICE_DIR`, `NOVA_KB_VOICE_BIN`,
  `NOVA_KB_VOICE_ARECORD`, `NOVA_KB_VOICE_WHISPER`,
  `NOVA_KB_VOICE_ROUTE=none`, `NOVA_KB_VOICE_MODEL`,
  `NOVA_KB_VOICE_PROMPT`.
- Khi ghi âm quá ngắn/câm sẽ báo `Không nghe rõ, thử lại.`; thiếu
  `arecord`/`whisper-cli`/mô hình hoặc lỗi mic báo rõ trong `msg`.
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
- Nhập giọng nói chạy offline bằng `whisper-cli` nên cần mô hình trong
  `/opt/model` (userdata, không nằm trong initramfs); máy chưa có mô hình
  sẽ báo `Không nghe rõ, thử lại.`/lỗi, các phím khác vẫn hoạt động.
- Shell VQE mật khẩu Wi-Fi/PIN không hiện toolbar nên không có mic; ô số
  (IP) nhận văn bản giọng nói nhưng vẫn phải qua kiểm tra IPv4 khi lưu.
