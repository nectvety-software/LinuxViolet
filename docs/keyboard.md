# Bàn phím hệ thống — một bàn phím cho toàn OS

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.keyboard` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

NovaLinux chỉ có **một** bàn phím hệ thống. Mọi màn hình shell, launcher,
trình duyệt và (qua runtime) ứng dụng QEAF đều dùng chung layout, hình học
và bộ gõ; không màn hình/app nào tự vẽ bàn phím riêng.

## Nguồn sự thật duy nhất

| Thành phần | Vị trí |
|---|---|
| Layout phím (`kb_rows`: trang 0 chữ, trang 1 số/ký tự), hình học (`kb_layout`, `kb_key_box`, `kb_hit`), Telex tiếng Việt (`kb_telex_*`) | `tools/ui-kit/nova-kb.{c,h}` |
| Vẽ cho app dùng nova-ui (browser C, Files, IoT, Nova AI, music/video player qua `vui`) | `kb_draw()` / `kb_draw_toolbar()` — giao diện Material You Expressive pastel: phím chữ viên thuốc trắng, phím đặc biệt lavender (`p.special`), ký hiệu phụ nhỏ phía trên, icon Material Icons qua `nv_icon` |
| Nhập bằng giọng nói (mic trên thanh công cụ, tool index 6) | `tools/ui-kit/nova-kb-voice.h` (client header-only) + `tools/keyboard-voice/main.c` → `/usr/bin/nova-kb-voice` |
| Vẽ cho shell VQE (Wi-Fi, thư mục đổi tên/PIN) | `vq_kb_draw_geo()` / `vq_kb_draw_geo_ex()` trong `tools/shell-vq/screens_chrome.c` — vẽ bằng node VQE theo đúng hình học `kb_key_box` và bảng màu `kb_theme_palette`, thanh công cụ 5 biểu tượng giống `kb_draw_toolbar` |
| Overlay bàn phím cho ứng dụng QEAF | `tools/qeaf/src/qeaf_host.c` (`qeaf_host_present` vẽ `kb_draw_toolbar`/`kb_draw` hoặc `kb_clip_draw`; `qeaf_host_ime_touch` xử lý chạm) + `qeaf-run.c` |
| Xin nhập văn bản từ app QEAF (ABI v8) | `qeaf_ime_request/poll/cancel` trong `framework/application_api/qeaf_os_services.h` của VQEAFEngine |

Trước đây Wi-Fi trong shell VQE có bảng phím riêng (`wk_abc`/`wk_num`) và
thư mục dùng `kb_draw()` vẽ thẳng lên DRM — cách vẽ sau bị lớp VQE ghi đè
khi present nên phím không bao giờ hiện trên máy thật. Cả hai nay đã chuyển
về `kb_rows` + `vq_kb_draw_geo` (xác minh trên máy: đổi tên thư mục gõ/xoá/
lưu bình thường).

## Giao diện Material You Expressive (cập nhật 2026-12-30)

- **Bảng màu pastel mặc định (Mint):** nền bàn phím `#E5F4DF` bo tròn hai
  góc trên, phím chữ trắng `#FFFFFF` dạng viên thuốc (`44%` chiều cao),
  phím chức năng lavender `#E4DFFC` (`?123`/`ABC`, Shift, Backspace, `.`),
  trạng thái bật (`Shift`/`?123`/`VI` Telex đang bật) dùng `p.active`
  (`#CBBFFA`). Khi tắt Expressive thì góc phím vuông nhỏ (`6u`) và nền
  góc trên vuông.
- **Hàng phím dưới cùng (cả hai trang):** `?123` (4 nửa phím, mở trang
  số/ký hiệu), `VI`/`EN` (3 nửa, `K_LANG` đổi Telex ngay trên ô đang gõ),
  `,` (2), phím Space (6 nửa, nhãn `Tiếng Việt`/`English` theo trạng thái
  Telex), `.` (2, chấm tròn căn giữa quang học), Enter (3, icon kính lúp
  `search` `U+E8B6`). Tổng mỗi hàng đúng `20` nửa phím (hàng chữ thứ hai
  thụt đầu `indent=1` cân đối hai bên).
- **Thanh công cụ 5 biểu tượng (5 slots trực quan):**
  1. Huy hiệu olive `X` khi có bảng mở hoặc lưới ứng dụng
     `apps` (`0xE5C3`) — **tool id `0`** (mở/đóng menu bàn phím).
  2. Cây đũa thần `auto_fix_high` (`0xE663`) — **tool id `1`** (bảng Công
     cụ viết / mẫu câu chèn nhanh). Bị ẩn nếu tắt `kb_ai_tools`.
  3. Mặt cười `mood` (`0xE7F2`) — **tool id `3`** (bảng Ký tự & Biểu cảm).
  4. Clipboard `content_paste` (`0xE14F`) — **tool id `5`** (luôn là
     Clipboard để mọi caller giữ nguyên bảng lịch sử + quy tắc bảo mật).
  5. Mic `mic` (`0xE029`) trên huy hiệu **hoa mặt trời 16 cánh** olive — **tool id `6`** (giữ nguyên mic Whisper `nova-kb-voice`: đỏ + `stop` khi
     đang nghe, `graphic_eq` khi đang nhận dạng). Bị ẩn nếu tắt `kb_voice_key`.

  Vị trí tâm 5 slot theo phần trăm chiều ngang vùng phím (đã nhân theo bố
  cục một tay nếu bật): `{8, 25, 42, 59, 92}%`, bán kính hit `22u`.

- **Giữ nguyên 100% tính năng:** Telex (`K_LANG`/`kb_telex_*`), Shift,
  `?123`/`ABC` (`K_PAGE`), Backspace, Space, Enter, Clipboard (`tool 5`),
  Mic Whisper (`tool 6`), các keypad shell VQE và runtime QEAF IME. Tool
  mới (`0`, `1`, `3`) mở bảng nội bộ vẽ ngay trong `kb_draw()` nên app
  không cần code vẽ riêng.

## Cài đặt bàn phím & tuỳ chỉnh bền vững

Có **hai lối vào cùng đọc/ghi một tập file cấu hình** trong thư mục trạng
thái (`/opt/state` mặc định, ghi đè bằng biến môi trường `NOVA_STATE_DIR`
cho test/host; ghi file nguyên tử `.tmp` rồi `rename` qua `kb_pref_set`):

1. **Cài đặt hệ thống → Bàn phím** (mục `Hệ thống` trong `nova-shell`):
   - `Cài đặt bàn phím` (`vq_settings_sub = 27`): các hàng gạt switch dạng
     track olive + thumb trắng + dấu check xanh lá (công cụ viết, nút menu,
     nhập giọng nói, Telex mặc định `kb_vi`, diện mạo Expressive, gợi ý số
     & ký hiệu phụ), thẻ `Chủ đề & bố cục` dẫn tới trang chọn chủ đề, chu
     trình một tay và trang bản cập nhật; nút reset góc phải khôi phục mặc
     định. Cuộn dọc chuẩn `settings_view` (`VQE_FLAG_SCROLL`).
   - `Chủ đề bàn phím` (`vq_settings_sub = 28`): 5 thẻ xem trước mini
     keyboard + mô tả + vòng check olive cho 5 chủ đề `0..4` (`Mint pastel`,
     `Lavender mơ`, `Peach kem`, `Sky mist`, `Olive đêm` — chủ đề tối).
   - `Bản cập nhật` (`vq_settings_sub = 29`): thẻ `Thao tác` (trạng thái
     phiên bản ROM thật, mở rộng ghi chú phiên bản, đặt lại mặc định) và
     thẻ `Có gì mới` với badge phiên bản `0.1.0` và chân trang
     `Nova Keyboard 0.1.0`. Back (`A_BACK` hoặc cử chỉ Back) đi qua
     `vq_kb_settings_parent(sub)` để quay về đúng trang cha (`28/29 → 27`).
2. **Menu trực tiếp trên bàn phím** (chạm icon lưới ở góc trái toolbar):
   - Bảng 2×3 thẻ trắng (`KB_PANEL_MENU`): Cài đặt, Công cụ viết, Soạn thảo
     (ký tự), Chủ đề, Một tay, Cập nhật; chấm trang ở giữa và nút viên
     thuốc viền olive góc phải mở nhanh bảng ký tự.
   - Các sub-panel (`KB_PANEL_*`) có toolbar hiển thị liên tục phía trên
     (slot đầu thành nút `X` đóng bảng; icon công cụ đang mở được tô sáng
     nền olive), hàng header ngay dưới toolbar gồm nút tròn trắng `←` quay
     lại trang cha (hoặc đóng bảng), tiêu đề đậm và nút vuông olive `✓`
     đóng bảng.
   - **Panel API:**
     - `kb_panel_open()` / `kb_panel_set(panel)` / `kb_panel_tap(g, x, y)`.
     - `kb_panel_tap` trả `1` khi đã nuốt thao tác (bao gồm chèn mẫu câu/ký
       tự vào hàng đợi nội bộ). Nó **trả `0`** cho chạm Clipboard (`5`) và
       mic (`6`) đồng thời tự đóng bảng đang mở để caller xử lý native
       theo quy tắc bảo mật hiện có.
     - Caller rút văn bản chèn từ bảng bằng
       `while (kb_panel_take_text(buf, sizeof(buf))) { ... }` (hàm trả
       độ dài và xoá hàng đợi sau mỗi lần lấy). Đã nối vào `qeaf_host.c`,
       `browser/main.c`, `files/main.c`, `iot/main.c`, `nova-ai/main.c`,
       `launcher/launcher.c` (hàng đợi UTF-8 được lọc ký tự phù hợp với
       từng ô nhập; ô PIN/mật khẩu/số cổng không nhận mẫu chữ thường).

Các file cấu hình (mỗi file là một số nguyên, đặt trong `kb_state_dir()`):

| File | Mặc định | Ý nghĩa |
|---|---|---|
| `kb_theme` | `0` | Chủ đề `0` Mint, `1` Lavender, `2` Peach, `3` Sky, `4` Olive đêm |
| `kb_expressive` | `1` | Bật viên thuốc bo tròn / bo góc trên |
| `kb_hints` | `1` | Hiện ký hiệu/số gợi ý nhỏ trên phím chữ |
| `kb_onehand` | `0` | `0` toàn chiều rộng, `1` dồn trái, `2` dồn phải (thu hẹp còn `76%` trong `kb_key_box()` nên cả vẽ lẫn `kb_hit` cùng khớp, không đổi `struct kb_geo`) |
| `kb_ai_tools` | `1` | Hiện nút cây đũa công cụ viết trên thanh |
| `kb_menu_key` | `1` | Hiện nút menu lưới (khi panel đang mở nút này vẫn hiện thành `X` để đóng panel) |
| `kb_voice_key` | `1` | Hiện nút mic trên thanh |
| `kb_vi` | `0` | Trạng thái Telex tiếng Việt mặc định (`kb_prefs_reset_defaults()` **không** xoá `kb_vi`) |

Cache cấu hình trong `nova-kb.c` tự làm mới tối đa sau 300ms và bị vô hiệu
ngay trong `kb_pref_set()` hoặc khi `kb_state_dir()` thay đổi.

## Quy ước dùng bàn phím

- **Trang chữ** (mặc định): QWERTY + ký hiệu phụ trên từng phím, Shift,
  phím `?123` sang trang số, phím `VI`/`EN` bật/tắt Telex tiếng Việt, phím
  Enter (kính lúp) kết thúc nhập. **Trang số**: chữ số + ký hiệu + `ABC`
  quay lại. Nhãn `?123`/`ABC` giữ mã `K_PAGE`, `VI` giữ mã `K_LANG` nên
  caller cũ chỉ cần xử lý `code` như trước.
- Telex chỉ áp cho trường văn bản thường; trường mật khẩu và số (PIN, IP,
  cổng IoT) **không** áp Telex. Lưu ý `kb_telex_key()` chỉ gọi khi Telex
  đang bật (`t->active` trong engine là cờ đang theo dõi từ đang gõ, được
  reset bằng `kb_telex_end()` sau Space/Enter/xuống dòng).
- Chiều cao một hàng phím `50u` (`u = width/360` = 3 px trên màn 1080 px),
  khoảng cách hàng `4u`, viền ngoài `kbm = 5u`, khe phím `gap = 4u`, bốn
  hàng, chạm vào vùng phím qua `kb_hit()` (chung `kb_key_box()` với lúc
  vẽ nên phím không bao giờ lệch, kể cả ở chế độ một tay).
- **Tương thích ABI:** `struct kb_geo` giữ nguyên đúng 10 trường `int`
  (`40` byte, mirror bởi `KbGeo` trong `tools/firefox-rs/src/lib.rs`) và
  `NOVA_KB_COMPONENT_VERSION` giữ `0.1.0`.
- Các nút điều khiển dùng **font Material Icons**: Backspace
  (`U+E14A`), Enter kính lúp (`U+E8B6`), Shift mũi tên lên (`U+E5D8`),
  nút menu lưới `apps` (`U+E5C3`), đũa thần (`U+E663`), mặt cười mood
  (`U+E7F2` — lưu ý `U+EA64` trong font bundled là icon bát mì ramen,
  không phải mặt cười). Shell VQE dùng `vq_icon` cùng codepoint.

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
