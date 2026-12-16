# NovaLinux UI — lưới bố cục, status bar, Control Center và cử chỉ

Launcher là chương trình trực tiếp DRM/KMS (`tools/launcher/launcher.c`), dùng
bộ kit `tools/ui-kit/nova-ui.c` cho framebuffer, vẽ chữ 8×16, evdev và nhận
diện cử chỉ. Toạ độ UI là pixel thật của màn hình **1080×2340** (không scale
lớp UI); double buffer + page flip có chờ vblank sau mỗi lần flip nên không nháy.

## 0. Hệ thiết kế QEAFIVELS Fluent Minimal

Palette là **token runtime** trong `struct nv_theme_t` (`nova-ui.h`), truy
cập qua macro `NV_BG`, `NV_PANEL`, `NV_PANEL2`, `NV_PANEL3`, `NV_BORDER`,
`NV_DIVIDER`, `NV_TEXT`, `NV_DIM`, `NV_FAINT`, `NV_ACCENT`, `NV_ACCENT2`,
`NV_ACCENT_SOFT`, `NV_ON_ACCENT`, `NV_DANGER`, `NV_WARN`, `NV_DONE`,
`NV_BLUE` (hằng cố định). Nhờ vậy mọi màn hình tự đổi theo theme mà không
cần sửa từng chỗ; màu hue của icon/app vẫn là hằng compile-time.

| Token | Dark (charcoal) | Light (neutral) |
|---|---|---|
| `bg` / `surface` / `surface_hi` | `#0f1317` / `#171c22` / `#20262e` | `#f4f6f7` / `#ffffff` / `#eef2f4` |
| `border` / `divider` | `#2c353f` / `#232b34` | `#cfd9e0` / `#dae2e8` |
| `text` / `text2` / `text3` | `#f2f5f7` / `#a7b3be` / `#71808c` | `#151f29` / `#53626e` / `#83919c` |
| `accent` / `accent_hi` / soft | `#2bb095` / `#43cfb2` / `#14352f` | `#128f79` / `#2bb095` / `#d8efe9` |
| `on_accent` | `#032019` | `#ffffff` |

- `nv_theme_init()` đọc `NOVA_THEME` (dùng cho preview host) hoặc
  `/opt/state/theme` (`dark`/`light`), gọi trong `nv_ui_init()`.
- `nv_theme_set_dark()` đổi palette và ghi `/opt/state/theme`; tile **Theme**
  trong Control Center gọi hàm này. Không cần khởi động lại app.
- **Chọn đúng hàm viền**: `nv_frame()` vẽ hộp **góc vuông** (chỉ nhận độ
  dày `t`), nên không dùng cho field bo góc — viền vuông sẽ lòi ra ngoài
  góc bo. Dùng `nv_rrect_outline(x, y, w, h, r, t, rgb)` cho field/card bo
  góc; hàm chỉ vẽ vành, không tô lại ruột nên chữ bên trong còn nguyên.
- Hình khối Fluent: `nv_rrect()` / `nv_rrect_outline()` (bo góc theo inset
  từng dòng) và `nv_mix()` (trộn màu 0..255) trong ui-kit.
- Hairline phải đọc được: đo bằng WCAG thì dark có `divider` 1.20:1 và
  `border` 1.38:1 trên surface; light ban đầu chỉ 1.18:1 / 1.32:1 nên
  hairline gần như mất. Đã nâng light thành `border #cfd9e0` (1.43:1) và
  `divider #dae2e8` (1.31:1) để hai theme có cùng độ tương phản. Đây là
  ngưỡng **trang trí** (đường phân cách), không phải ngưỡng chữ; chữ vẫn
  giữ ≥ 3:1 (`text3` 3.23:1 trên surface trắng). Panel chuẩn =
  hairline `NV_BORDER` + surface `NV_PANEL` (`panel()`), card = surface
  `NV_PANEL` bo 20 dp (`card()`), input = `NV_PANEL2`.
- Wallpaper Home: gradient charcoal→teal (dark) hoặc trắng→xanh nhạt
  (light) với hai dải sáng chéo màu teal/blue rất nhẹ, vẽ theo từng dòng.
- Nút và phím dùng cùng ngôn ngữ: nền `NV_PANEL2`, hover/active bằng
  `NV_ACCENT_SOFT`, CTA `NV_ACCENT` + chữ `NV_ON_ACCENT`. Không dùng emoji
  làm icon; glyph vector/pixel-art giữ nguyên bộ hiện có.

## 1. Hệ lưới bố cục

Bố cục lấy theo spec lưới mobile tham khảo (4 cột, margin/gutter 16 px,
status bar 24 px, app bar và bottom nav 56 px):

- **1 dp = `min(W,H) / 360` px** → 3 px trên màn 1080. Mọi kích thước đi qua
  `dp(n)` (hàm) thay vì hằng số px. Khi xoay ngang (W=2340, H=1080) dp vẫn
  là 3 px nên UI không phình to; các màn hình chính reflow theo `land()`
  (xem mục 14).
- Lưới **4 cột** cho nội dung, kiểu stretch: `margin = gutter = 16 dp` (48 px),
  `col_w = (W - 2·margin - 3·gutter) / 4 = 210 px` (70 dp).
  - `col_x(i)` = x của cột `i` (0..3): 48, 306, 564, 822.
  - `col_span(n)` = bề rộng khi chiếm `n` cột liền nhau (vd. 2 cột = 468 px).
  - Lưới icon ở **space Apps** dùng **5 cột** riêng (`tile_w = (W - 2·margin -
    4·gutter) / 5 = 158 px`), cuộn dọc theo hàng.
- Dải cử chỉ hệ thống (đơn nguồn sự thật trong ui-kit, dùng chung với bộ nhận
  diện): `nv_gesture_strip_height()` = 170 px (đáy, Home/Recents),
  `nv_back_strip_width()` = 90 px (mép trái/phải, Back),
  `nv_status_strip_height()` = 150 px (đỉnh, Control Center). Dock và các
  điều khiển tương tác được đặt **trên** dải đáy.
- Các dải dọc:

| Dải | Hằng | Giá trị 1080×2340 |
|---|---|---|
| Status bar | `sb_h` | 24 dp = 72 px |
| App bar | `appbar_h` | 56 dp = 168 px |
| Bottom navigation | `nav_h` | 56 dp = 168 px |
| Home indicator | `ind_h` | 24 dp = 72 px (cử chỉ, không phải 3 nút) |

- Dẫn xuất: `nav_y() = H - ind_h - nav_h` (2100), `body_y() = sb_h + appbar_h`
  (240), `body_bottom() = nav_y - 16 dp` (2052); dock ở Home có
  `dock_y = H - nv_gesture_strip_height() - nav_h` (2002).
- `layout_init()` chạy sau `nv_ui_init()` (và sau khi launcher giành lại DRM
  master khi app thoát); mọi hàm vẽ/hit-test đọc các biến này lúc chạy.
- Prefab cũ (`SB_H = 96`, `MARGIN = 36`) đã bị bỏ; không quay lại toạ độ px cứng.

## 2. Status bar

Vẽ bởi `nv_status_bar()` trong `tools/ui-kit/nova-status.c`, cao 24 dp
(`nv_status_height()` = 72 px ở 1080), nền trong suốt (hiện trên nền của từng
màn hình). Launcher, browser và app QEAF đọc cùng `nv_status_collect()` và vẽ
cùng một hình học; shell VQE vẽ lại đúng bố cục đó trong `shell_screens.c`.
Kiểu Android: đồng hồ bên trái, cụm icon bên phải.

| Vị trí | Nội dung |
|---|---|
| Trái | Đồng hồ `HH:MM`, cỡ glyph 3 (48 px), tại `x = margin` |
| Phải → trái | Pin: khung tròn 74×42 dp(1) outline + fill tỉ lệ, phần trăm nằm ngay bên trái (cỡ 2) |
| | Wi-Fi: fan 3 vạch + chấm, rộng 64 px, tâm dọc `sb_h/2` |
| | Sóng: 4 vạch cao 14/24/34/44 px, căn phải, tâm dọc `sb_h/2` |

- Pin đổi màu: `NV_ACCENT` khi đang sạc, `NV_DANGER` khi ≤ 15%, còn lại
  `NV_TEXT`; nhãn phần trăm dùng `NV_GREEN` khi đầy. Khi đang sạc, tia sét
  được vẽ chồng bên trong icon pin. Không có pin (`capacity` âm) hiển thị `--`.
- Nhãn pin dùng chung `battery_label()`: `"78% Charging"`, `"14% Low"`,
  `"100% Full"` (hiện ở card System, màn khoá, Control Center); mức thấp kèm
  icon cảnh báo.
- Wi-Fi vẽ `NV_ACCENT` khi một interface `wlan0..3` ở trạng thái `up`,
  `NV_DIM` khi tắt hoặc không có phần cứng.
- Số vạch sóng phản ánh USB link: `0` khi interface down, `2` khi có link
  nhưng chưa có IP, `4` khi đã có địa chỉ.
- App QEAF chừa dải trên `nv_status_height()` (72 px); canvas 720×1560 được
  letterbox trong phần còn lại, runtime vẽ status bar và nuốt chạm bắt đầu
  trong dải này.
- Không đưa Bluetooth/chuông lên status bar. Màn khoá (`LOCK`) ẩn status bar;
  **kéo từ đỉnh xuống lần đầu** sẽ hiện status bar tạm thời (3 giây, chính
  sách PXA "reveal-first"), lần kéo tiếp theo mới mở Control Center.

## 3. Các màn hình

`enum` màn hình: `SCR_HOME, SCR_BUSY, SCR_CONFIRM, SCR_RESULT,
SCR_LOCK, SCR_QUICK, SCR_RECENTS, SCR_FILES, SCR_VIEW, SCR_SETTING, SCR_PROMPT,
SCR_APPINFO, SCR_GALLERY, SCR_PHOTO`.

`SCR_HOME` là một pager **2 space** vuốt ngang (`space` = 0/1), mỗi space có
chấm chỉ báo riêng phía trên dock:

| Màn hình | Nội dung chính | Tương tác |
|---|---|---|
| `HOME` — space 0 (dashboard) | Wallpaper gradient; đồng hồ lớn (cỡ 11) + ngày + dòng USB link; widget **Now Playing**; search bar; card **System** (gauge CPU/RAM/Storage + pin), card **Today** (lịch) | Chạm status bar mở Control Center, chạm search bar mở bàn phím lọc app, nút media prev/toggle/next |
| `HOME` — space 1 (apps) | Lưới icon 5 cột cuộn dọc: shortcut hệ thống (Phone, Messages, Camera, Gallery, Browser, Settings, Files, Music, Recent) rồi app đã cài; dock ở đáy; khi bàn phím mở có ô lọc phía trên | Chạm để chạy; vuốt dọc để cuộn; **giữ 500 ms** icon để kéo vào dock |
| `SETTINGS` | Danh sách cài đặt chung: About device, Software update, Storage, Language, Date & time, Sleep & display, Wi-Fi, Bluetooth, Mobile network, Hotspot, Battery | Chạm một mục để mở chi tiết (`SETTING`) |
| `SETTING` | Chi tiết một mục với dữ liệu thật (kernel/hostname/uptime, dung lượng, IP, pin, ...) | Mũi tên **Back trên title bar** (56 px, kiểu Material `arrow_back`); không còn nút Back ở đáy; trang **Hotspot** có nút đáy **USB options** mở sheet "Use USB for" |
| `WIFI` | Bộ chọn mạng: thẻ trạng thái (SSID, IP, cường độ), danh sách AP quét được (Open/Secured, băng tần, dBm) và sheet nhập mật khẩu dùng bàn phím ảo | Chạm AP để nối; Enter nối, Hide huỷ; nút Scan; Back bằng mũi tên trên title bar |

Ngoài các `SCR_*` còn có **sheet overlay "Use USB for"** (`draw_usb_sheet`):
tiêu đề + phụ đề, 3 hàng radio **Charge only** (không chia sẻ dữ liệu),
**File transfer** (MTP qua FunctionFS), **USB tethering** (RNDIS + SSH).
Sheet tự mở khi phát hiện cắm cáp (màn hình đang mở khoá, không OOBE/BUSY),
tự đóng khi rút cáp, chạm ra ngoài để đóng; chạy `usb-mode <mode>` ở nền và
lưu `/opt/state/usb_mode`. Chi tiết ở [usb.md](usb.md).

Chuyển space: vuốt ngang (PAGE) hoặc chạm nửa trái/phải của hàng chấm. Settings
là **màn hình riêng** (shortcut Settings trong dock/lưới), không nằm trên pager.

**Bàn phím ảo mặc định** (`kb_draw()`, `kb_layout()`, `kb_hit()` trong
`tools/ui-kit/nova-kb.c`): launcher và browser dùng chung module này. Thiết kế
Fluent, cao **264 dp (~792 px, khoảng 34% màn hình)**. Nền `NV_BG`, phím
`NV_PANEL2` / phím chức năng `NV_PANEL` bo góc có vệt sáng nhẹ ở cạnh trên;
phím **Enter** tô `NV_ACCENT` với quầng accent và chữ `NV_ON_ACCENT`; phím
bật (Shift, `123`, `VI`) dùng `NV_ACCENT_SOFT` + chữ `NV_ACCENT`. Toolbar
7 icon tiện ích: search, GIF, sticker, emoji, settings, clipboard, mic. Bốn
hàng phím: QWERTY, hàng `ASDF` thụt lề, hàng `Shift + ZXCVBNM + Backspace`,
hàng cuối `123 / VI / "," / space (icon mic) / "." / Enter`. Phím chữ in
**ký hiệu phụ ở trên** (`1…0` trên `Q…P`, `- / : ; ( ) $ & "` trên `A…L`,
`@ . # ~ ? ! +` trên `Z…M`). Hàng phím rộng 20 đơn vị nửa phím; phím thường
2, shift/backspace 3, space 8, enter 3. Trang số (`123`) có chữ số, ký hiệu
và nút `ABC`. Hình học và hit-test dùng chung `kb_layout()` / `kb_hit()`.

Phím **VI/EN** (hàng cuối) bật/tắt bộ gõ **Telex** tiếng Việt; trạng thái
lưu ở `/opt/state/kb_vi` (mặc định tắt, chọn "Tiếng Việt" trong OOBE sẽ
bật). Telex chỉ áp dụng cho chế độ nhập văn bản (lọc app, AI, IME), không
áp dụng mật khẩu Wi-Fi/URL — quy tắc và cách vẽ dấu ở mục 13.

Mở bằng cách chạm search bar ở dashboard; gõ để lọc lưới Apps ngay khi nhập
(`space_match()`). `Enter`/`Hide` đóng và xoá lọc; nút Back (cử chỉ mép hoặc
`handle_back()`) đóng bàn phím trước khi back màn hình. `Mic/Paste/Emoji` báo
toast vì chưa có dịch vụ tương ứng. Hiện bàn phím thuộc shell (launcher) —
app khách chưa có kênh IME riêng.

Vẽ khung: mỗi `draw_*()` chỉ vẽ vào back buffer, không tự `nv_present()`;
`draw_current()` vẽ màn hình, chồng bàn phím ảo + chip screenshot rồi
`nv_present()` **một lần**. Với DRM double buffering, present sau khi vẽ
overlay sẽ page-flip đúng buffer vừa vẽ — tránh lỗi bàn phím không hiện
(present trong `draw_*()` rồi vẽ overlay lên buffer kia) hoặc overlay đè lên
khung cũ (present lần hai sau overlay). Hàng phím cuối có **6 phím**
(`kb_abc4`/`kb_num4`, kể cả Enter teal); khai báo số phím phải khớp mảng.

**IME hệ thống**: mọi app (hệ thống hoặc app cài) có thể xin nhập văn bản qua
Unix socket `/run/nova-ime.sock` (`ime_start()`, `ime_poll()`,
`ime_finish()`): client gửi `TEXT\n`, launcher mở bàn phím, người dùng gõ rồi
Enter → trả `OK <chuỗi>\n`; huỷ/Back → `CANCEL\n`. Launcher dùng trực tiếp
`kb_mode` 0–4 cho các màn của mình.

| Màn hình | Nội dung chính | Tương tác |
|---|---|---|
| `FILES` | Trình quản lý tệp: đường dẫn hiện tại, danh sách mục (icon thư mục/tệp, tên, DIR hoặc dung lượng), nút Up / Root / Apps / **SD** / **Drives** trong bottom nav. **SD** phát hiện thẻ nhớ ngoài (`/dev/mmcblk1`) và mở `/mnt/sdcard`; nếu thẻ đã cắm nhưng chưa mount thì launcher tự mount (exFAT/VFAT) qua task nền "Mounting SD card" | Chạm thư mục để mở, chạm `..` để lên, chạm tệp để xem; tệp `.qeapp/.vqea/.vqea-run` mở hộp Install/Run; vuốt dọc để cuộn; chạm SD khi không có thẻ báo "No SD card", rút thẻ khi đang duyệt SD tự quay về `/` |
| `DRIVES` | Danh sách phân vùng `mmcblk0p*`: tên GPT (qua `gptnames`), `/dev/...`, dung lượng MB, mount point hoặc "not mounted"; cuộn được | Chạm ổ đã mount để duyệt trong FILES; ổ chưa mount được mount **read-only** vào `/mnt/<tên>` rồi mở; nút Files để quay lại |
| `VIEW` | Xem nội dung tệp text (tối đa 4 KB đầu), tệp nhị phân chỉ báo dung lượng; nút Back | Vuốt dọc để cuộn, chạm Back để về FILES |
| `GALLERY` | Thư viện ảnh: quét `/opt/state/DCIM` (ảnh JPEG của camera) và `/opt/state/DCIM/Screenshots`, sắp mới nhất trước; lưới 3 cột thumbnail 320×420 fit-khung (giữ tỉ lệ), decode bằng `stb_image` và cache 18 ảnh, tối đa 2 ảnh decode mỗi khung để không chặn UI; header hiện số ảnh | Chạm thumbnail mở `PHOTO`; vuốt dọc cuộn 1 hàng, vuốt ngang cuộn 1 trang; icon back ở titlebar về Home |
| `PHOTO` | Xem ảnh toàn màn hình: decode kích thước gốc, fit vào vùng nội dung (viền đen), tên tệp trên app bar | Vuốt ngang chuyển ảnh trước/sau; **chụm hai ngón để phóng to (1×–6×, thu nhỏ về 1×)**, khi zoom app bar hiện hệ số; icon back ở titlebar hoặc cử chỉ Back quay lại `GALLERY` |
| `PROMPT` | Action sheet dùng chung: gói QEAF (tên tệp, loại gói, **Install / Run / Cancel**), menu app (**App info / Dock / Uninstall / Shortcuts / Cancel**) với submenu **Shortcuts** (**Open app / Clear recent / Back**) và xác nhận gỡ cài đặt | Install chạy `qeaf-install` ở nền rồi quét lại app; Run chuyển màn hình cho `qeaf-run` (hoặc chạy trực tiếp `.vqea-run`); Dock ghim/bỏ ghim app khỏi dock; Clear recent xoá app khỏi danh sách recent; Uninstall xoá `/opt/apps/<id>` sau khi xác nhận |
| `APPINFO` | Thông tin app: icon, tên, App ID, Execute, Icon key, đường dẫn cài đặt | Mũi tên Back trên title bar |
| `BROWSER` | Trình duyệt tích hợp (fallback): thanh địa chỉ (sửa bằng bàn phím ảo), trang `about:nova` (trạng thái Wi-Fi/USB), nội dung render HTML thành text kèm màu CSS cơ bản; nút Go/Home. Shortcut **Browser** ưu tiên chạy app `nova-browser` (`tools/browser/`) khi có trong rootfs | Chạm thanh địa chỉ để gõ URL, Go để tải (`wget`), vuốt dọc để cuộn trang, Back về Home |
| `BUSY` | App bar tiêu đề tác vụ, spinner, log nền (tải index / cài app) | Không nhận cử chỉ (trừ Back) |
| `CONFIRM` | Modal Reboot / Power off / Cancel trên nền Home | Chạm lựa chọn |
| `RESULT` | Kết quả DONE/FAILED + thông điệp (cắt theo bề rộng) + nút OK | Chạm OK để về Home và quét lại app |
| `LOCK` | Đồng hồ lớn (cỡ 16), ngày, pin, gợi ý "tap to unlock", home indicator | Chạm bất kỳ để mở khoá; phím POWER cũng mở khoá |
| `QUICK` | Control Center QEAFIVELS Fluent (mục 4) | Chạm tile Fluent/pill, chạm nền trống để đóng |
| `RECENTS` | Tối đa 6 app gần nhất, thẻ 2 cột (icon + tên + OPEN) | Chạm thẻ để mở lại app; giữ thẻ rồi hất lên để tắt hẳn |
| `MUSIC` | Thư viện nhạc **quét đệ quy toàn thiết bị** (wav/mp3/ogg/flac; bỏ proc/sys/dev/run/tmp/modem/btfw…), sắp theo đường dẫn, danh sách cuộn được; card Now Playing dùng chung `draw_media()` (art, tên, nghệ sĩ, tiến trình, prev/play/next), mỗi track hiện thời lượng + thư mục; nút Play/Pause và Rescan. App công bố một **media session** với daemon `nova-media` (metadata, state, actions, custom `shuffle`) nên widget/Control Center điều khiển được nó | Chạm track để phát và mở trình phát, chạm nút media, Rescan quét lại, vuốt dọc để cuộn danh sách |
| `PLAYER` | Trình phát media toàn màn hình: bìa lớn, tên bài/nghệ sĩ, thanh tiến trình + thời gian (chạm để seek), 3 nút tròn prev/play-pause/next; ghi chú "no audio output" khi chưa có soundcard | Chạm nút điều khiển, chạm thanh tiến trình để seek; Back (title bar) về danh sách Music |

Hình học chính (1080×2340):

- **HOME** (`home_geo()`): space 0 — đồng hồ `y = 120` (cỡ 11), ngày
  `y = 312`, dòng USB link `y = 384`, widget media 468×312 góc phải, search
  bar `y = 480` cao 108, card System/Today `y = 636` cao 390. Space 1 — lưới
  icon bắt đầu `y = 120`, ô 158×252 cách 48 px, cuộn theo hàng. Space 2 — tiêu
  đề Settings `y = 96`, danh sách `y = 192`, mỗi mục cao 156 px cách 12 px.
  Dock `y = 2002` cao 168 (trên dải cử chỉ đáy 170 px), chấm space `y = 1942`,
  home indicator ở đáy.
- **BUSY**: spinner tại `y = 264`; khung log từ `y = 384` tới `body_bottom`,
  mỗi dòng 36 px; "Please wait..." trong vùng bottom nav.
- **CONFIRM** (`confirm_geo()`): hộp 936×588 căn giữa; 3 hàng cao 120 px,
  cách 18 px.
- **RESULT** (`result_geo()`): `DONE/FAILED` tại `y = 889`, thông điệp
  `y = 1129`, nút OK 480×144 tại `y = 1684`.
- **LOCK**: đồng hồ tại `27% H`, ngày +96 dp, pin +136 dp, vạch accent
  `52% H`, gợi ý `55% H`, tên hệ thống `60% H`.
- **RECENTS** (`recents_geo()`): bắt đầu `y = 288`, thẻ 468×540, cách 48 px,
  3 hàng × 2 cột = 6 thẻ.
- **WIFI** (`wifi_geo()`): thẻ trạng thái tại `y = body_y() + 8` cao 64 dp;
  danh sách AP bắt đầu thêm 10 dp, mỗi dòng 48 dp cách 6 dp; sheet mật khẩu
  nằm ngay trên bàn phím ảo (cao 136 dp).

**Dock và kéo thả** (`dock_ids`, `handle_long/drag/drop`): dock có 4 slot, mỗi
slot là một app id (`/opt/apps/<id>`) hoặc shortcut hệ thống (`phone`,
`messages`, `browser`, `quick` = Control Center, `files`, `store`, `recents`).
Mặc định: Phone / Messages / Browser / Settings. Giữ icon 500 ms rồi kéo:

- kéo icon app từ space Apps hoặc từ dock (settings shortcuts) thả vào slot dock → gán vào slot;
- kéo icon dock sang slot khác → hoán đổi;
- kéo icon dock ra ngoài dock → xoá slot (hiện ô viền rỗng).

Cấu hình lưu ở `/opt/state/dock` (4 dòng). Lock và Power chỉ còn trong
Control Center (tile POWER), không nằm ở dock.

Giữ 500 ms **không di chuyển** rồi nhả = mở menu icon (**App info / Dock /
Uninstall / Shortcuts**); nếu đã di chuyển thì là kéo-thả dock như trên
(`drag_moved`).

Khi mở một app thật, launcher chạy hoạt ảnh phóng icon từ điểm chạm lên toàn
màn hình (`launch_anim()`, 7 khung) trước khi nhường màn hình cho app, thay
cho cú nháy đen tức thời.

**Now Playing widget** (card góc phải trên Home, `draw_media()`): nguồn
dữ liệu là snapshot chuẩn `/opt/state/media` do daemon media session ghi
(`TITLE=`, `ARTIST=`, `POS=`, `DUR=`, `STATE=play|pause`). Lệnh điều khiển
(prev/toggle/next/seek) gửi tới daemon qua socket `/run/nova-media.sock`
(`nv_media_send_cmd("active", …)`) và daemon định tuyến tới app sở hữu phiên
đang active — UI không tự chạm vào player. Widget hiện bìa giả (icon nhạc),
tên bài/nghệ sĩ, thanh tiến trình (chạm để seek) và 3 nút điều khiển; không
có phiên nào thì hiện "No media". Khi daemon không chạy, launcher rơi về
đường cũ: app media tự ghi `/opt/state/media` và đọc `/opt/state/media.ctl`.

### Media session (`nova-media`)

Daemon `nova-media` (khởi động từ `/init`, socket `/run/nova-media.sock`)
tách app phát media khỏi giao diện hệ thống:

- **Producer** (app Music, sau này video app khác) mở phiên bằng
  `nv_media_open(app)` rồi công bố `META` (title/artist/album/art), `POS`,
  `STATE play|pause|stop`, `ACTIONS` (play/pause/next/prev/seek/custom) và
  `CUSTOM <id> <label>`; app poll `nv_media_poll()` để nhận `CMD …` do daemon
  chuyển về.
- **Controller** (widget, Control Center, lock screen, `mediactl`) đọc
  `nv_media_get_snapshot()` / `LIST` / `WATCH` và gửi `CMD <id|active> <verb>
  [arg]`. Daemon chọn phiên active theo thứ tự: đang phát và mới thay đổi
  nhất; không có phiên nào đang phát thì phiên mới nhất. Lệnh chỉ được gửi
  khi phiên khai báo hỗ trợ action đó.
- API C nằm ở `tools/media/nova-media.h` (biên dịch trực tiếp vào launcher);
  CLI `mediactl status|list|play|pause|toggle|next|prev|seek <s>|action <id>`;
  test tích hợp host `tools/media/test-media.sh`.
- App Music công bố custom action `shuffle`; khi nhận `action shuffle` nó bật
  chế độ phát ngẫu nhiên và cập nhật nhãn ("Shuffle on/off").

Recent apps được ghi khi app được chạy: `recent_push()` đưa id lên đầu, khử
trùng, giới hạn `MAX_RECENT = 6`. Thẻ được ánh xạ lại qua `app_index()` để bỏ
qua app đã bị xoá.

Home indicator: pill 108×4 dp căn giữa trong vùng `ind_h` ở đáy mọi màn hình
(`home_indicator()`), vẽ bằng `disc()` ở hai đầu cho tròn.

### Màn hình Wi-Fi (`WIFI`)

Mở từ tile `W` trong Control Center hoặc mục **Wi-Fi** ở space Settings.
Màn hình tự chạy quét (`wpa_cli scan`, khoảng 4 giây trong `BUSY`) rồi liệt kê
AP:

- Thẻ trên cùng: `Connected` + SSID + IP (màu `NV_ACCENT`), `No IP address`
  (đang liên kết, chờ DHCP) hoặc `Not connected`; vạch sóng bên phải.
- Mỗi dòng AP: SSID, `Open`/`Secured`, băng tần và dBm; AP đang kết nối có
  viền `NV_ACCENT`. Danh sách xếp theo cường độ giảm dần, vuốt dọc để cuộn.
- Chạm AP mở: nối ngay. AP có bảo mật: sheet `JOIN NETWORK` hiện phía trên bàn
  phím ảo, mật khẩu hiển thị dạng `*`; `Enter` nối, `Hide`/Back huỷ. Mật khẩu
  WPA phải dài 8–63 ký tự.
- Kết nối và DHCP chạy nền qua `/usr/bin/wifi-join` (`BUSY`), kết quả hiện
  toast (`Connected to ...` / `Could not join ...`) rồi quay lại danh sách.
- Credential được `save_config` ghi vào `/opt/wifi/wpa_supplicant.conf` (nếu
  userdata mount được), nên lần boot sau `wifi-up.sh` tự nối lại và chạy
  `udhcpc`.

Cơ chế firmware/QRTR/WLFW và luồng `wifi-join` được mô tả đầy đủ trong
[wifi.md](wifi.md).

## 4. Control Center (QEAFIVELS Fluent)

Mở bằng cử chỉ vuốt từ mép trên xuống hoặc chạm status bar ở Home. Nền
`NV_BG` (không redraw wallpaper), các module nổi bên trên theo lưới.

Bố cục (`quick_geo()`, đơn vị dp, 1080×2340):

```
y0 = sb_h + 16          header: "CONTROL CENTER"  ...  pin %
┌────────── 2 cột (468) ──────────┐ ┌── 1 cột ──┐ ┌── 1 cột ──┐
│  Cụm kết nối 2×2 (468 vuông)   │ │ ☀ sáng    │ │ ♪ âm lượng│
│  ⚑ W                            │ │ ▓▓▓▓▓     │ │ ▓▓▓       │
│  B ☾                            │ │ 94%       │ │ 50%       │
└─────────────────────────────────┘ └───────────┘ └───────────┘
┌──────────────────────────── Now Playing ────────────────────────────┐
│  ♪  Tên bài / nghệ sĩ                    thanh tiến trình            │
│  ⏮  ⏯  ⏭                                          1:42 / 4:05        │
└─────────────────────────────────────────────────────────────────────┘
     ▢        ▢        ▢        ▢        (Torch / Theme / Lock / Power)
     ▢        ▢        ▢        ▢        (Files / Recent / Settings / Rotate)
USB UP 192.168.42.129   WLAN …
```

Thông số (tại 1080×2340): lề `margin`, khoảng cách module `gutter`
(48 px), **tile Fluent** kết nối 48 dp (144 px, `CC_D`), padding/gap
66/72 px cho cụm; 2 pill dọc mỗi cái rộng 1 cột, cao bằng cụm; tile toggle
52 dp (156 px) trên lưới 4 cột.

- Header: "CONTROL CENTER" bên trái, nhãn pin (`battery_label()`) bên phải.
- **Tile Fluent** (`quick_circle()`): hình vuông bo `34%` cạnh. Bật: tô kín
  màu hue của tile, glyph trắng hoặc tối theo độ sáng hue. Tắt: nền
  `NV_PANEL2` + hairline `NV_BORDER`. Không khả dụng: nền trộn `NV_DIVIDER`,
  glyph `NV_FAINT`, chạm vào hiện toast giải thích. Nhãn dưới tile (cỡ 1 cho
  cụm, cỡ 2 cho grid).
- Cụm kết nối: Airplane, Wi-Fi, Bluetooth, DND (hit-test theo hình chữ nhật
  của tile).
- Hai pill dọc dùng chung một *capture region* (`nv_capture_region()`): chạm
  và **kéo lên/xuống trong pill** phát `NV_EV_DRAG` liên tục thay vì tap/gesture:
  - cột sáng: fill `NV_TEXT`, ánh xạ 256–4095, ghi ngay ra backlight;
  - cột âm lượng: fill `NV_ACCENT2`, lưu mức vào `/opt/state/volume` và gửi
    `volume <n>` vào `/opt/state/media.ctl` cho app media (chưa có driver âm
    thanh trong hệ).
  Nhả tay (`NV_EV_DROP`) áp giá trị cuối và mới ghi state; thanh mục tiêu
  được khoá suốt một lần kéo nên rung tay qua rãnh không đổi thanh, và chỉ
  vẽ lại khi giá trị đổi nên kéo không bị nháy.
- Card media: dùng chung `draw_media()` với widget ở Home; 3 nút
  prev/toggle/next gửi lệnh qua media session daemon
  (`nv_media_send_cmd("active", …)`), fallback `/opt/state/media.ctl`; chạm
  thanh tiến trình gửi `seek <ms>`.
- 8 tile: Torch, **Theme** (đổi dark/light và ghi `/opt/state/theme`), Lock,
  Power, Files, Recent, Settings, **Rotate** (mỗi lần chạm xoay 90°:
  0 → 90 → 180 → 270 → 0, xem mục 14).
- Bố cục ngang (`quick_geo()` khi `land()`): cụm kết nối 2 cột, hai pill
  dọc cùng chiều cao, card media chiếm phần còn lại bên phải; 8 tile xếp
  **một hàng ngang** (`toggle_center()`), dòng USB/WLAN bên dưới.
- **Chụp màn hình**: vuốt **3 ngón** bất kỳ hướng (tâm dịch ≥ 200 px) hoặc
  tổ hợp **VOLUMEDOWN + POWER**. Nếu Control Center đang mở, panel được ẩn
  trước rồi mới chụp. Ảnh PNG 24-bit ghi đúng khung đang hiển thị (buffer
  front `mem2` sau flip) vào `/opt/state/DCIM/Screenshots/` với tên
  `Screenshot_YYYYmmdd_HHMMSS.png`. Sau khi lưu, **thumbnail xem trước** hiện
  ở góc trái dưới (khung 192 px rộng, trên dải cử chỉ) trong 5 giây; chạm
  thumbnail mở ngay ảnh đó trong `PHOTO`, hết hạn thì tự biến mất. Chỉ chụp
  được UI launcher; khi app (browser/camera) đang giữ màn hình thì không (app
  sở hữu DRM master và framebuffer riêng).
- Dòng trạng thái USB link + IP và WLAN nằm ngay dưới lưới tile.
- Toast (`qmsg`) hiện phía trên home indicator 4 giây.
- **Chỉ dải cử chỉ đáy (home indicator) đóng panel** bằng cử chỉ HOME; vuốt
  lên/xuống trong panel không còn đóng. Chạm vùng trống vẫn đóng.
- Panel vẽ nền tối trực tiếp (không redraw wallpaper phía sau) để thao tác
  vuốt mượt, không nháy.

## 5. Cử chỉ điều hướng

Tóm tắt hành vi:

| Thao tác | Kết quả |
|---|---|
| Vuốt cạnh trái → phải | Back |
| Vuốt cạnh phải → trái | Back |
| Vuốt dưới → lên | Home |
| Vuốt dưới → lên rồi giữ 350 ms | Recent Apps |
| Vuốt trên → xuống | Notification Center / Control Center — *Pull-down / Swipe-down from top edge* |
| Vuốt ngang trái/phải | Chuyển trang |
| Vuốt dọc giữa màn hình | Cuộn nội dung (bước nhỏ) |

Ngoài cử chỉ điều hướng, ui-kit còn báo chuỗi **kéo-thả** khi giữ nguyên một
chỗ 500 ms: `NV_EV_LONG` → `NV_EV_DRAG` (mỗi lần di chuyển) → `NV_EV_DROP`
(nhả tay). Chuỗi này không bao giờ kèm theo tap hay gesture điều hướng.

Thuật ngữ chuẩn cho cụm mép dưới (WindowInsets / UIKit / Wayland):

- **Bottom Edge Swipe-up** — vuốt bắt đầu từ vùng thanh điều hướng/gesture pill
  sát mép dưới, tách với thao tác cuộn nội dung bên trong app.
- **Swipe Up to Go Home** — gạt dứt khoát từ đáy: app ẩn xuống nền và về
  Launcher (`NV_GESTURE_HOME`).
- **Swipe Up and Hold** — kéo lên tới giữa màn hình rồi giữ: mở trình đa nhiệm
  (`NV_GESTURE_RECENTS`).
- **Swipe Away / Flick Up to Dismiss** — trong màn đa nhiệm, giữ một thẻ rồi
  hất lên: xoá khỏi recents và `pkill` tiến trình app (tắt hẳn).

App thoát bằng swipe-up ghi `/opt/state/after_app` (`home`/`recents`) để
launcher biết quay về đâu.

Nhận diện nằm trong `nv_poll()` / `gesture_classify()` của
`tools/ui-kit/nova-ui.c`. Điểm bắt đầu được chốt ở `SYN_REPORT` đầu tiên
của lần chạm; **phân loại chỉ xảy ra khi nhả tay**, nên chạm và kéo thông
thường không bị hiểu nhầm thành điều hướng. Ngưỡng tính theo pixel trên
1080×2340:

| Cử chỉ | Điều kiện | Kết quả |
|---|---|---|
| Vuốt cạnh trái → phải | bắt đầu `x < 90`, `dx ≥ 220`, `|dx| > 2|dy|` | `BACK` |
| Vuốt cạnh phải → trái | bắt đầu `x > W-90`, `dx ≤ -220`, `|dx| > 2|dy|` | `BACK` |
| Vuốt dưới → lên | bắt đầu `y ≥ H-170`, `dy ≤ -260`, `|dy| > 2|dx|` | `HOME` |
| Vuốt dưới → lên rồi **giữ ≥ 350 ms** | như trên; mốc thời gian ghi khi vượt 260 px lên, nhả tay sau mốc ≥ 350 ms | `RECENTS` |
| Vuốt trên → xuống | bắt đầu `y < 150`, `dy ≥ 240`, `|dy| > 2|dx|` | `NOTIF` (mở Control Center) |
| Vuốt ngang giữa màn hình | `|dx| ≥ 220`, `|dx| > 2|dy|`, không bắt đầu ở vùng mép | `PAGE_NEXT` (trái) / `PAGE_PREV` (phải) |
| Vuốt dọc giữa màn hình | `|dy| ≥ 220`, `|dy| > 2|dx|`, bắt đầu trong vùng giữa | `SCROLL_UP` / `SCROLL_DOWN` |

`nv_poll()` trả về `3` khi có cử chỉ; launcher đọc loại bằng
`nv_gesture_kind()` và xử lý ở `handle_gesture()`:

- `BACK`: đang ở Quick/Recents/Confirm/Result → về Home; ở Home hoặc
  Lock thì không làm gì; ở Busy thì bỏ qua.
- `HOME`: về Home từ mọi màn hình (kể cả Lock).
- `RECENTS`: mở màn Recent Apps.
- `NOTIF`: làm mới trạng thái toggle rồi mở Control Center.
- `PAGE_NEXT/PREV` ở Home: chuyển space (dashboard ↔ apps ↔ settings).
- `SCROLL_*` ở space Apps: cuộn lưới icon 3 hàng mỗi lần.
- `PAGE_*` = chuyển trang: ở Files cuộn đúng một trang
  (`store_geo().maxrows`, `files_geo().maxrows` dòng), ở VIEW cuộn 40 dòng,
  ở Gallery cuộn một trang lưới, ở Photo chuyển ảnh trước/sau; có kẹp biên.
- `SCROLL_*` = cuộn nội dung: Files cuộn 3 dòng mỗi lần, VIEW cuộn
  10 dòng, space Apps cuộn 3 hàng, Gallery cuộn 1 hàng.
- Ở các màn hình khác, `PAGE_*` quy về `BACK`.
- **3 ngón vuốt** (bất kỳ hướng, tâm dịch ≥ 200 px) = chụp màn hình; chạm
  bằng ≥ 2 ngón không bao giờ kích hoạt nút/tap bên dưới.
- **2 ngón chụm/mở** = pinch, trả event `NV_EV_PINCH` (tâm hai ngón); app đọc
  `nv_pinch_dist2()/nv_pinch_base_dist2()` để lấy tỉ lệ so với lúc bắt đầu
  (absolute, không mất mốc vì `nv_poll` chỉ trả một event mỗi lần). Photo
  dùng tỉ lệ này nhân với zoom lúc đặt ngón, giới hạn 1×–6×. Pinch không
  kích hoạt long-press/drag.

Phím cứng (`handle_key()`): VOLUMEUP/VOLUMEDOWN chỉnh độ sáng ±341 và vẽ
lại Control Center nếu đang mở; POWER bật/tắt màn khoá. Tổ hợp
**VOLUMEDOWN + POWER** trong 900 ms chụp màn hình (lưu ý POWER được hoãn
350 ms trước khi khoá để phím thứ hai kịp hoàn tất tổ hợp). Mọi cách chụp
đều ẩn Control Center trước nếu panel đang mở.

## 6. USB debugging

Kênh điều khiển từ PC qua chính cáp USB (SSH trên RNDIS), dùng bởi
`tools/debug.py`:

- Launcher đọc lệnh từ `/opt/state/debug/cmd` (mỗi lần một dòng) và ghi khung
  hình đang hiển thị ra `/opt/state/debug/frame.ppm` khi thấy
  `/opt/state/debug/want_frame`.
- `nova-browser` cũng đọc cùng kênh này khi đang mở: `tap`, `url <url>`,
  `swipe up|down|left|right|back`, `reload`, `key 116`; khung hình ghi ra
  `frame.ppm` kèm trạng thái view/list_off/scroll trong `state.txt`.
- Lệnh: `tap X Y`, `swipe up|down|left|right|home|recents|back|notif`,
  `text <chuỗi>`, `key <mã>`, `space <0..2>`, `launch <chỉ số>`,
  `screenshot` (chụp PNG; ẩn Control Center trước nếu đang mở).
- PC: `python tools/debug.py screen out/screen.png` chụp màn hình;
  `tap / swipe / text / key / space / launch` bơm input tương ứng.
- Khung hình lấy từ buffer đang hiển thị (double buffer: `mem2` sau flip);
  PPM được đổi sang PNG bằng `tools/qeaf/ppm2png.py`.

## 7. Build, preview và triển khai

Build nhanh hai chương trình UI ra `out/ui/`:

```sh
bash tools/build-ui.sh
```

Hoặc launcher được build và nhúng vào initramfs bởi `build/make_rootfs.sh`:

```sh
aarch64-linux-gnu-gcc-12 -static -Os -s \
    -I tools/ui-kit -o $RF/usr/bin/nova-launcher \
    tools/launcher/launcher.c tools/ui-kit/nova-ui.c
```

**Preview trên host** (không cần điện thoại, không cần DRM): `preview.c` giả
lập nova-ui trên canvas 1080×2340 trong bộ nhớ và render mọi màn hình ra PPM.

```sh
bash tools/launcher/preview.sh      # -> tools/launcher/preview-out/*.png
NOVA_THEME=light bash tools/launcher/preview.sh   # bản light
python3 tools/launcher/ascii.py tools/launcher/preview-out/home.ppm 96
```

`ascii.py` in bản đồ sáng thô của ảnh PPM ra terminal để soát bố cục khi không
xem được ảnh.

**Preview app Files và Browser** (cùng harness, nhưng đọc `main.c` của app):

```sh
# Files: 7 cảnh, gồm cả bản light
cd tools/files && gcc ... preview.c ../../.hostbuild/shim.c && ../../.hostbuild/files-bin

# Browser: 10 cảnh (home, list, history, tabs, page, page-scrolled, menu,
# home-light, list-light, page-light)
cd tools/browser && PATH=/c/msys64/ucrt64/bin:$PATH gcc -O1 -w -D_GNU_SOURCE \
  -include ../../.hostbuild/hostcompat.h -I../ui-kit -Ivendor -I. \
  -o ../../.hostbuild/browser-bin preview.c js.c wml.c ../ui-kit/nova-kb.c \
  ../../.hostbuild/hostcompat.c ../../.hostbuild/browser-support.c \
  vendor/quickjs.c vendor/dtoa.c vendor/libregexp.c vendor/libunicode.c -lm
../../.hostbuild/browser-bin
python .hostbuild/ppm2png.py tools/browser/*.ppm
```

Host preview dùng font Roboto thật qua `tools/ui-kit/preview-ttf.h`
(`STB_TRUETYPE_IMPLEMENTATION`, blend qua `pv_blend()`), nên số đo khớp máy:
`nv_text(x, y, s, …)` đặt **mép trên của em box**, tâm dọc là
`y + (band_h - 16*s)/2`. `preview-ttf.h` tìm font theo nhiều đường dẫn
(`PV_FONT_PATH`, `../ui-kit/fonts/…`, `/usr/share/fonts/…`) vì mỗi app chạy
preview ở cwd khác nhau.

Script soát ảnh (trong `.hostbuild/`, chỉ dùng trên host): `ppmcheck.py` liệt
kê band nội dung; `ppmband.py` in run màu từng dòng quét; `ppmcolor.py` gom
màu theo bbox; `ppmcontrast.py` tính tỉ lệ tương phản WCAG của token;
`ppmascii.py` in bản đồ ASCII để đọc bố cục.

Sau khi sửa UI: chạy `bash build/make_rootfs.sh` rồi `bash build/build_boot.sh`
để có ảnh boot mới; ghi sha256 để flash qua recovery.

Test nhanh không cần flash (điện thoại đang ở recovery hoặc hệ thống):

```sh
export MSYS2_ARG_CONV_EXCL='*'
python tools/ssh-exec.py run "pkill -x nova-launcher; rm -f /tmp/nova-launcher"
python tools/ssh-exec.py put out/ui/nova-launcher /tmp/nova-launcher
python tools/ssh-exec.py run "chmod +x /tmp/nova-launcher; \
  setsid /tmp/nova-launcher >/tmp/launcher.log 2>&1 < /dev/null & sleep 2; \
  pgrep -x nova-launcher; cat /tmp/launcher.log"
```

Lưu ý:

- `pkill` + `rm` trước khi upload vì binary đang chạy gây "text file busy".
- Nếu đang ở recovery, `pkill recovery-ui` trước để nhả DRM master.
- Log `drm: conn=... crtc=... mode=1080x2340...` + `flip: ok` là dấu hiệu
  display hoạt động.

## 8. Ứng dụng trình duyệt (nova-browser)

`tools/browser/` port engine WML/HTML của Qeafbrowser v1.7 (`wml.c`, giữ
nguyên logic parse/wrap) lên nền Linux native: front-end dùng nova-ui
(1080×2340, cảm ứng), tải trang bằng busybox `wget` (HTTP/HTTPS theo CA store
của hệ), lịch sử trang giữ trong RAM. App được build cùng rootfs và cài tại
`/usr/bin/nova-browser`; shortcut Browser của launcher chạy app này, trình
duyệt tích hợp chỉ còn là fallback.

- **Lưới bố cục**: cùng hệ với app Files (mục 1). Mọi band của trang chủ
  suy ra từ band phía trên trong `home_geo()`, không có offset chỉnh tay:
  `search_y = sbh + 8`, `search_h = 48`, `chips_y = search_y + 48 + 12`,
  `chip_h = 34`, `greet_y = chips_y + 34 + 20`, `grid_y = greet_y + 4·16 +
  12 + 16 + 28 + 4`, `recent_y = grid_y + 2·row_pitch + 16 + 32`. Nhờ vậy
  đổi một hằng là cả trang reflow. `ui_u = min(w,h)/360` nên `dp()` co theo
  màn hình; ở 1080×2340 thì `ui_u = 3`, margin 48 px, tile 219 px.
- **Trang chủ**: **một** ô tìm kiếm (radius 12, `NV_PANEL` + viền
  `NV_BORDER` bo tròn), hàng chip phân đoạn 4 mục (Explore/News/Saved/Tabs)
  trên track `NV_PANEL3` với pill đang chọn ở `NV_PANEL`, lời chào `s=4` và
  dòng ngày `NovaLinux DD Mon` ở `s=2`/`NV_FAINT`, lưới "Frequently visited"
  4×2 (ô 56 dp squircle màu thương hiệu + nhãn `s=2`; ô thứ 8 là "More"),
  "Recent pages" là **một** panel liền 3 dòng 56 dp có hairline, và bottom
  nav 5 mục. Phiên bản trước xếp hai ô nhập chồng nhau (search pill + ô
  "Ask AI" viền gradient) cùng mở một bàn phím, cùng một hàng chip viền
  xanh, lời chào `s=5` kèm pill ngày trông như filter, lưới shortcut chữ
  cái, card "Nova Assistant" 3 nút rỗng và recent pages dạng card ngang bị
  cắt mất thẻ thứ ba.
- **Danh sách** (Saved / History / Tabs) dùng chung một hình thức với app
  Files: một `panel_fill()` liền sau cả danh sách, dòng 64 dp, tile 36 dp
  (màu thương hiệu cho bookmark, `NV_PANEL2` + icon cho history/tab,
  `NV_ACCENT_SOFT` cho tab đang mở), hairline inset theo cột chữ. Bo góc
  trên/dưới về 0 khi mép của nhóm đã cuộn khỏi màn hình nên không có góc bo
  nào lơ lửng giữa danh sách.
- **Thanh công cụ kiểu Chrome** khi mở trang (`TB_H = 56`): back, forward
  (mờ khi hết stack, chevron có hướng), ô địa chỉ cao 40 dp radius 12 có
  ổ khóa (`NV_DONE` = HTTPS, `NV_WARN` = HTTP) và nút reload, số tab ở
  `NV_ACCENT`, menu ⋮. Ô địa chỉ có viền `NV_BORDER`, chuyển `NV_ACCENT`
  khi đang sửa. Chạm ô để sửa URL bằng bàn phím trong app; nhập chuỗi không
  phải URL (có dấu cách, không có dấu chấm) sẽ tìm trên DuckDuckGo HTML.
- **Theme**: mọi màu UI lấy từ role `NV_*`, không còn hằng màu cố định
  (`NV_MAGENTA`/`NV_PURPLE`/`NV_CYAN` đã bỏ; chỉ hue thương hiệu của
  bookmark giữ nguyên). Chạy đúng ở cả `theme_dark` và `theme_light`; đổi
  theme bằng `/opt/state/theme` hoặc biến `NOVA_THEME`.
- **Tab**: tối đa 8 tab, mỗi tab giữ stack back/forward riêng và vị trí
  cuộn; danh sách tab (nút số tab hoặc Menu / bottom nav) cho chuyển, đóng
  tab, "+ New". Trạng thái tab nằm trong RAM (mất khi thoát app).
- **Bookmark** lưu ở `/opt/state/nova-bookmarks` (tối đa 32, mặc định
  YouTube, Facebook, VnExpress, Shopee, Wikipedia, Google, Canva). Menu có
  "Bookmark this page"/"Remove bookmark"; danh sách Saved cho xoá từng dòng.
- **Lịch sử** lưu bền ở `/opt/state/nova-history` (80 mục gần nhất, kèm
  tiêu đề và thời gian). Màn History có nút Clear; danh sách cuộn được.
- **Cache đĩa** ở `/opt/state/nova-cache` (`<hash>` + `<hash>.meta`). Trang
  mới hơn 10 phút được dùng lại; reload luôn ra mạng; khi mất mạng có thể
  dùng bản cũ (toast "Offline: cached copy"); Menu có "Clear cache".
- **VPN**: hook proxy HTTP CONNECT. Đặt `host:port` trong
  `/opt/state/nova-vpn.conf`, bật/tắt bằng dòng "VPN" trong Menu (trạng thái
  lưu ở `/opt/state/nova-vpn.on`); khi bật, `wget` nhận `http_proxy` và
  `https_proxy`. Đây không phải tunnel WireGuard/OpenVPN — cần proxy bên
  ngoài; khi chưa cấu hình Menu hiện "VPN: not configured".
- **Cuộn**: kéo ngón tay trong vùng nội dung để cuộn theo từng pixel, thả
  nhanh có quán tính; thanh cuộn mảnh bên phải. Vuốt dọc/ngang vẫn cuộn
  trang và danh sách (Saved/History/Tabs) khi cử chỉ không rơi vào vùng
  kéo. Vùng kéo chừa dải Back trái/phải và dải Home đáy cho cử chỉ hệ
  thống.
- Trang được wrap theo `SCR_W = 984` px; scale chữ theo style của engine
  (`style_scale()` dùng chung cho layout và vẽ); chạm dòng có link để mở.
  Giới hạn một trang: 8192 dòng, 512 link, 128 ảnh, buffer HTML 2 MB.
- **Ảnh inline**: parser nhận `<img>` (`src`, `data-src`, `srcset`); URL
  tương đối được resolve theo địa chỉ trang. Ảnh tải bằng `wget` vào
  `/opt/state/nova-cache/img/` và giải mã PNG/JPEG/BMP/GIF bằng `stb_image`
  (vendor, public domain). Ảnh scale vừa bề rộng nội dung 984 px (không phóng
  to ảnh nhỏ), chặn cao 400 dp, canh giữa, vẽ qua `nv_blit_rgb()` và clip
  theo vùng nội dung. Mỗi lần tải trang lấy tối đa 24 ảnh mới, tổng pixel đã
  giải mã chặn ở 24 MB; ảnh lỗi hiển thị alt text như trước.
- **Debug USB** (giống launcher): ghi lệnh vào `/opt/state/debug/cmd`
  (`tap X Y`, `url <url>`, `swipe up|down|left|right|back`, `reload`,
  `key 116`), tạo `/opt/state/debug/want_frame` để nhận
  `/opt/state/debug/frame.ppm`.
- **JavaScript** (QuickJS-ng v0.18, MIT, vendor ở `tools/browser/vendor/`):
  trang được parse thành DOM nhỏ, script inline chạy trên DOM rồi serialize
  lại thành HTML cho renderer dòng (`tools/browser/js.c`). Hỗ trợ DOM cơ bản
  (`querySelector`, `createElement`/`appendChild`, `textContent`/`innerHTML`,
  attributes, `classList`, `style`), event (`click`, `load`,
  `DOMContentLoaded`, `addEventListener`), `setTimeout`/`setInterval`,
  `alert` (toast 4 giây), `document.title` và `location.href` (kèm resolve URL
  tương đối). Không có fetch/XHR/canvas; `<script src>` bị bỏ qua; lỗi script
  ghi vào `/tmp/nova-browser-js.log`. Giới hạn 24 MB heap và 2 giây mỗi lần
  chạy script/timer.
- Test engine trên host: `tools/browser/test_wml.c` in các dòng đã parse;
  `tools/browser/test_js.c` kiểm tra DOM/event/timer/navigation;
  `tools/browser/preview.c` render giao diện ra PPM.

## 9. Ứng dụng camera (nova-camera)

`tools/camera/` là app camera cho **webcam USB UVC** (`/dev/video*`): preview
trực tiếp, chụp JPEG, quay AVI (MJPEG/YUY2), lưu vào `/opt/state/DCIM`; được
cài tại `/usr/bin/nova-camera` và chạy từ shortcut **Camera** trong dock.
Ảnh JPEG và screenshot đều xem lại được trong **Gallery** của launcher.
Thanh trên hiện độ phân giải/định dạng/fps và đồng hồ REC; nút chuyển camera
chỉ hiện khi có từ hai thiết bị trở lên. Camera trong máy (IMX586) không hỗ
trợ vì cần CamX HAL Android. Chi tiết V4L2, AVI, giới hạn và test:
[camera.md](camera.md).

## 10. Ghi chú triển khai
- Mọi glyph là ô 8×16 phóng to theo hệ số nguyên. Bảng font sinh từ
  **Roboto** (wght 400, wdth 75 để vừa ô 8 px; baseline hàng 13) bằng
  `tools/ui-kit/gen_font_roboto.py`; glyph rộng hơn 8 px bị thu ngang, font
  gốc + license OFL nằm ở `tools/ui-kit/fonts/`. **Tiếng Việt
  có dấu** được vẽ thật: `nv_text()` tách codepoint qua bảng `vn_lo`/`vn_up`
  thành glyph gốc + ô dấu trong lưới 8×16 (xem mục 13). Ký tự Latin có dấu
  **không** thuộc bảng Việt (ü, ñ, ö, ç…) đi qua bảng sinh tự động
  `tools/ui-kit/nova-xlit.h` (`gen_xlit.py`) để bỏ dấu ("München" →
  "Munchen"); ký tự không ánh xạ được in thành `?`. Câu chữ dài được cắt
  bằng `trunc()` theo bề rộng pixel trước khi vẽ.
- Vẽ hình tròn bằng thuật toán Bresenham (`disc()`), không cần thư viện đồ
  hoạ hay `libm`.
- Màu dùng chung token `nova-ui.h` (mục 0): `NV_BG/PANEL/PANEL2/PANEL3/
  BORDER/DIVIDER/TEXT/DIM/FAINT/ACCENT/ACCENT2/ACCENT_SOFT/ON_ACCENT/
  DANGER/WARN/DONE/BLUE`, đổi theo theme lúc chạy.
- Icon ứng dụng (20 app: phone/messages/camera/…/assistant) là **ảnh bóng
  glossy 128×128 full-colour** vẽ trong **VPEPixel**
  (`D:/desktop-webapps/VPEPixel/tools/make_nova_app_icons.py`): nền trong
  suốt, gradient azure/cyan/mint + điểm nhấn ấm, specular trên-trái, bóng
  đổ dưới. `.vpe` nằm ở `Documents\VPE Pixel\tile\nova_apps`, xuất bản C
  bằng `tools/launcher/gen_color_icons.py` → `icons/nova_app_icons.h`
  (key trong suốt `0xFFFF`). `app_icon()` blit ảnh màu; tên không có art
  (wifi/battery/…) quay lại tile màu + glyph vector (`app_glyph()`). Icon
  chrome nhỏ (search/mic/scan, phím, media…) vẫn là pixel-art 24×24 RGB565
  (`tools/make_nova_icons.py` → `gen_icons.py` → `nova_icons.h`); mask được
  tô màu lúc vẽ (`icon_blit()`). Header đã sinh sẵn nên build không cần
  VPEPixel; khi đổi icon phải chạy lại script tương ứng.
- Hình học mỗi màn hình nằm trong một hàm `*_geo()` và **dùng chung cho cả
  vẽ lẫn hit-test** (`handle_tap()`), không lặp lại toạ độ.
- Khi thêm màn hình mới: thêm giá trị vào `enum`, một `case` trong
  `draw_current()`, nhánh trong `handle_tap()`/`handle_gesture()` và (nếu
  cần) trạng thái trong `handle_back()`; thêm ảnh vào `preview.c`.

## 11. Sleep và tiết kiệm điện

Hai cơ chế tách biệt:

- **Tiết kiệm điện (hệ điều hành/phần cứng)**:
  - *Screen Sleep*: sau `screen_timeout` giây không có input (mặc định 60 s,
    đổi trong Settings → Sleep & display: 30 s / 60 s / 2 min / 5 min /
    never), launcher tắt đèn nền (`nv_backlight(0)`); mọi input đánh thức và
    chính sự kiện đánh thức đó bị tiêu thụ.
  - *Deep Sleep*: nếu bật, sau 5 phút màn hình tắt launcher ghi `mem` vào
    `/sys/power/state` (kernel hỗ trợ `freeze mem`, `s2idle`/`deep`). Đây là
    tuỳ chọn **thử nghiệm** vì wake-up source chưa được kiểm chứng đầy đủ.
    Trước khi suspend, shell gỡ UDC khỏi gadget USB (DWC3 không suspend được
    khi gadget còn bind); sau khi wake nó gọi `usb-mode boot`. `usb-mode boot`
    kiểm tra UDC: nếu đã bind thì giữ nguyên, nếu đang trống (do deep sleep)
    thì dựng lại gadget tether, dừng mọi `udhcpd` cũ theo cmdline và xoá lease
    cũ để Windows nhận lại `192.168.42.2`. Đã kiểm chứng trên violet bằng cách
    gỡ UDC rồi chạy `usb-mode boot` (UDC bind lại `a600000.dwc3`, RNDIS DHCP
    và SSH 192.168.42.1 hoạt động trở lại).
- **Bedtime Mode (hỗ trợ giấc ngủ cho người dùng)**: bật ở Settings → Sleep &
  display (hoặc lưu ở `/opt/state/bedtime`). Khi bật: độ sáng bị hạ về 800/4095
  (lưu mức cũ ở `/opt/state/bright_saved`), bật DND, và màn khoá hiện
  "Good night - tap to wake" / "Bedtime mode" màu tím. Tắt sẽ khôi phục độ sáng.

Wi-Fi mặc định bật: `refresh_toggles()` chạy trong mỗi `sys_refresh()` nên khi
`wlan0` xuất hiện muộn (firmware load lúc boot), UI tự cập nhật thay vì báo
"hardware not available" mãi.

## 12. OOBE (thiết lập lần đầu) và PIN khoá máy

Khi `/opt/state/oobe_done` chưa tồn tại, `main()` gọi `oobe_begin()` trước khi
vào Home: chuỗi thiết lập chạy ngay trong launcher (giai đoạn cấu hình hệ
thống, trước shell). Trong OOBE, gesture Home/Recents/Notifications bị chặn;
Back chỉ lùi một bước. Chạy lại bằng debug command `oobe` (xoá cờ trước).

Các bước (`enum OB_*`, 11 màn + màn kết):

| Bước | Nội dung | Trạng thái ghi |
|---|---|---|
| Welcome | giới thiệu | — |
| Language | English / Tiếng Việt / 中文 / 日本語 | `/opt/state/lang` |
| Region | 6 khu vực | `/opt/state/region` |
| Keyboard | QWERTY / AZERTY / QWERTZ (bàn phím ảo hiện vẫn QWERTY) | `/opt/state/kb_layout` |
| Time zone | 8 mục, dùng chung `tz_list` với Settings, áp dụng ngay | `/opt/state/tzi`, `/opt/state/tz` |
| Network | Wi-Fi hiện trạng + nút mở `SCR_WIFI`; RNDIS USB | — |
| Updates | phiên bản, kernel, ghi chú cập nhật qua ảnh OS từ PC, license OSS | `/opt/state/license_ack` |
| Sign in | "Local account" (không có tài khoản cloud) | `/opt/state/owner=local` |
| PIN | keypad 4 số, nhập 2 lần | `/opt/state/pin_sha256` (SHA-256 hex) |
| Restore | dò `/opt/backups` + microSD tên `*.nova-backup` | — |
| Privacy | 4 toggle: diagnostic data, location, ads/personalization, device linking | `/opt/state/{diag,location,persona,devlink}` |
| Done | "Start using NovaLinux" | `/opt/state/oobe_done` |

Khi đã đặt PIN, màn khoá (`draw_lock()`) vẽ `draw_pinpad()` (dùng chung với
OOBE, hit-test qua `pinpad_hit()`); nhập đủ 4 số thì so SHA-256, sai hiện
"Wrong PIN - try again" 2 s và giữ màn khoá. Chưa đặt PIN thì giữ hành vi cũ
(tap để mở). Bedtime mode vẫn tap-to-wake như trước.

## 13. Bàn phím ảo: gõ tiếng Việt (Telex)

Bàn phím có phím `VI`/`EN` ở hàng cuối (giữa `123` và dấu `,`) để bật/tắt
chế độ Telex; trạng thái lưu ở `/opt/state/kb_vi` (mặc định tắt khi file chưa
có; bật bằng phím VI hoặc chọn "Tiếng Việt" ở bước Language của OOBE).
Chỉ áp dụng cho các chế độ nhập văn bản (lọc app, AI, IME); mật khẩu Wi-Fi
và URL luôn gõ thô.

Quy tắc Telex (`kb_telex_key` / `tl_step` trong `tools/ui-kit/nova-kb.c`):

| Gõ | Ra | Ghi chú |
|---|---|---|
| `s f r x j` | sắc, huyền, hỏi, ngã, nặng | gõ lại phím đó để lấy chữ thô (`ass` → `as`) |
| `z` | bỏ dấu thanh | nếu không có dấu thì ra chữ `z` |
| `aa ee oo` | â ê ô | khi chưa có dấu thanh |
| `w` | ư / ơ / ă | `uow` → `ươ`; `ww` ra `w` |
| `dd` | đ | |

Đặt dấu thanh: ưu tiên nguyên âm đã biến đổi (`â ê ô ơ ư ă`), từ 3 nguyên âm
trở lên đặt giữa, 2 nguyên âm đặt cuối nếu có phụ âm cuối, ngược lại đặt đầu
(`hoaf` → `hòa`); bỏ qua âm đầu `qu`/`gi` (`quas` → `quá`, `giaf` → `già`).
Mỗi từ được soạn lại từ chuỗi phím thô khi thêm/bớt ký tự, nên Backspace
tính lại dấu (`vieejt` → `việt`, Backspace → `việ`), Space/dấu câu/Enter
chốt từ hiện tại.

Vẽ dấu: `nova-ui.c` tách glyph ASCII gốc từ bảng 12×6 (`vn_lo`/`vn_up`)
rồi vẽ thêm các ô dấu trong lưới 8×16 — thanh ở hàng 0–2 (0–1 khi có dấu
mũ/trăng/móc), chấm dưới hàng 13–14, mũ/trăng/móc hàng 2–6, gạch ngang `đ`
hàng 9. Ký tự Việt được tính rộng 1 ô (8 px × scale). Ký tự Latin có dấu
khác bảng Việt (ü, ñ…) và emoji vẫn qua bảng chuyển tự `nova-xlit.h`.

Kiểm thử host: `tools/ui-kit/test-vn-render.c` render từng dấu rồi kiểm tra
pixel (hàng dấu, độ rộng, chồng dấu); `preview.c` kiểm tra chuỗi Telex
(`telex ... OK/FAIL`) và xuất `keyboard_vi.ppm`
(`gcc -O1 -I../ui-kit -I../vqg/engine preview.c ../ui-kit/nova-status.c ../ui-kit/nova-kb.c -o preview -lm`). Debug command `kbtext`
ghi nội dung ô nhập (UTF-8) ra `/opt/state/debug/kb_text.txt` để kiểm tra
trên máy thật.

Giới hạn: app QEAF vẽ chữ bằng font 8×8 ASCII riêng của runtime, nên chuỗi
tiếng Việt nhận qua `/run/nova-ime.sock` vẫn hiển thị `?` cho tới khi runtime
có bảng dấu (xem [qeaf.md](qeaf.md)). Launcher, Settings, Files, Wi-Fi và
browser (dùng `nova-ui.c`) hiển thị đủ dấu.

## 14. Xoay màn hình (manual rotation)

Máy không có cảm biến gia tốc được driver hỗ trợ, nên xoay là **thủ công**:
nút **Rotate** trong Control Center chạy
`nv_set_rotation((nv_rotation() + 90) % 360)` rồi `layout_init()` để reflow.
Góc hiện tại ghi vào `/opt/state/rotation` và được `nv_ui_init()` đọc lại, nên
mọi app dùng nova-ui (launcher, browser, camera, QEAF host) khởi động ở đúng
chiều đã chọn, kể cả sau reboot.

Mô hình trong `nova-ui.c`:

- App luôn vẽ trên **canvas logic** `fb.mem` (một dumb buffer thứ ba, kích
  thước `lw×lh`); với 90/270 thì `fb.w/h` đổi chỗ (2340×1080).
- Hai dumb buffer vật lý (1080×2340) là `fb.scan[0..1]`; mỗi `nv_present()`
  gọi `rot_copy()` đổi hệ toạ độ logical → physical rồi `PAGE_FLIP` + chờ
  vblank. Không bật `fb.dbl` ở chế độ xoay (code chụp màn hình dựa vào
  `dbl == 0` để đọc `fb.mem`).
- Công thức: 90° `(x,y) → (lh-1-y, x)`; 180° `(x,y) → (lw-1-x, lh-1-y)`;
  270° `(x,y) → (y, lw-1-x)`.
- Toạ độ cảm ứng thô (1080×2340) được `nv_touch_map()` đảo ngược về canvas
  logic ngay trong `nv_poll()`, nên hit-test và cử chỉ không cần biết đang
  xoay. Vùng cử chỉ hệ thống (`nv_gesture_strip_height()` v.v.) là pixel
  logic.
- Chụp màn hình ở chế độ xoay đọc `fb.mem` (canvas logic) nên ảnh ra đúng
  chiều người dùng đang thấy.
- `nv_set_rotation()` ghi state, rồi `nv_ui_release()` + `nv_ui_init()`
  (modeset lại, giữ DRM master). App phải gọi lại `layout_init()` sau đó.

Reflow đã làm: Home (dashboard 2 cột, lưới app 6 cột, dock), Settings (lưới
4 cột), Setting detail (cuộn dọc bằng gesture), Control Center, Lock/PIN
(keypad nửa phải, đồng hồ nửa trái). App QEAF giữ canvas 720×1560 và được
letterbox giữa màn hình, input biên dịch tương ứng (`qeaf_host.c`,
`qeaf-run.c`). Browser và camera dùng dp theo cạnh ngắn nhưng bố cục vẫn
theo chiều dọc — chưa có layout ngang riêng; OOBE chỉ hỗ trợ dọc.

Host preview: `tools/launcher/preview.c` chạy thêm một lượt landscape và xuất
`preview-out/land_{home,home_apps,settings,setting,quick,lock,lock_pin,recents}.png`
(nv_set_rotation/nv_rotation/nv_touch_map được mock).

## 15. VQE shell (`nova-shell`)

`tools/shell/` là shell chính mới, dựng **cây node VQE** của thư viện
VQGraphies (`tools/vqg/`) và chỉ dùng `nova-ui` làm lớp nền tảng (framebuffer,
input, cử chỉ). **Không dùng LVGL** — renderer, layout và font đều của VQE;
xem `docs/REMOVAL.md` của repo nguồn VQGraphies. Binary cài tại `/usr/bin/nova-shell`;
`init` chạy nó trước `nova-launcher` và chỉ rơi về launcher cũ khi shell
thoát với mã 0 (mục Settings → **Nova launcher**).

| Tệp | Vai trò |
|---|---|
| `nova-shell.c` | vòng lặp chính: VQE vẽ thẳng vào `nv_fb()->mem` với `stride` thật (DRM pitch padding), input → `vqe_input_pointer`, timeout/backlight, refresh theo phút/pin, kênh debug `/opt/state/debug` |
| `shell_internal.h` | kiểu dùng chung: `enum { S_LOCK, S_HOME, S_APPS, S_CONTROL, S_RECENTS, S_SETTINGS }`, palette, model app/recent, API core |
| `shell_core.c` | palette dark/light, cache font TTF, pin/đồng hồ/ngày (tiếng Việt), quét `/opt/apps/*/app.conf`, dock + recent, brightness/theme/rotate/torch lưu `/opt/state`, toast, fork/exec app |
| `shell_screens.c` | builder + callback cho sáu màn: lock, home (đồng hồ, lưới 4 cột, dock, chấm trang), app drawer cuộn, Control Center, recents, settings |
| `shell_icons.c` | icon mask 24×24 RGB565 (phong cách Fluent) từ `tools/launcher/icons/nova_icons.h`, ánh xạ theo tên app; mọi pixel khác khoá 0xFFFF được tô màu tint lúc vẽ |

- Toạ độ theo **dp** (`SDP(n) = 3·n` px trên 1080), gốc 1080×2340; mỗi màn
  là một cây node được dựng lại bằng `shell_rebuild()` khi đổi theme/trạng
  thái. Vẽ full-frame mỗi lần present.
- **Pitch/stride**: DRM dumb buffer có pitch padding (đo trên máy:
  `stride=1088` px, width 1080 px). `vqe_canvas_t` và `vqe_display_t` mang
  `stride`; dùng `vqe_display_set_fb_stride(disp, nv_fb()->mem,
  nv_fb()->stride/4)` trước mỗi `vqe_display_refresh`. Mọi ghi pixel đi qua
  `y*stride + x`; vẽ thẳng scanout, không copy tự trùng. Nếu bỏ stride, màn
  hình bị shear/nhiễu màu dù modeset + page flip vẫn báo OK.
- **Icon Fluent**: hai bộ icon trong VPEPixel. Icon chrome 24×24
  (`make_nova_icons.py`) vẫn là mask Fluent một màu, nét 2 px, bo góc hình
  học; `nova_icons.h` sinh bằng `python tools/launcher/gen_icons.py`, shell
  truyền tint (`P->ink`, `P->ink2`, ...) nên dùng được trên nền tối/sáng.
  Icon ứng dụng 128×128 (`make_nova_app_icons.py`) là ảnh glossy full-colour
  nền trong suốt, sinh header bằng `python tools/launcher/gen_color_icons.py`
  → `icons/nova_app_icons.h`; launcher blit thẳng (`app_color_blit`).
- **Kênh debug** (chỉ bản không `NOVA_SHELL_HOST`): ghi `/opt/state/debug/cmd`
  với `tap X Y`, `screen lock|home|apps|control|recents|settings`,
  `swipe up|down|left|right|back|home|recents|notif`; chạm
  `/opt/state/debug/want_frame` để shell ghi frame vừa present ra
  `frame.ppm` (P6 1080×2340, dùng stride thật). Lệnh debug được tính là
  input nên đánh thức màn đang tắt theo `screentimeout`.
- Font **TTF runtime**: `vqe_font` dùng `stb_truetype`, glyph nạp lười theo
  codepoint UTF-8 (`VQE_MAX_GLYPHS 1024`), nên hiển thị đủ dấu tiếng Việt.
  Font nhúng ở `/usr/share/fonts/Roboto.ttf` (Roboto wd75, giấy phép OFL tại
  `/usr/share/doc/nova/font-OFL.txt`); override bằng `-DNOVA_FONT_FILE=...`
  khi build/preview host.
- Control Center: sheet cao `62% H`, sáu tile bật/tắt (theme, xoay, torch,
  khoá, brightness cycle, launcher cũ), thanh sáng kéo được
  (`bright_x/y/w/h`).
- Màn khoá và Control Center có card **Now Playing** (`media_card()`): đọc
  snapshot `/opt/state/media`, hiện bìa/tên/nghệ sĩ/tiến trình + thời gian và
  3 nút prev/play-pause/next; lệnh gửi qua daemon `nova-media`
  (`nv_media_send_cmd("active", …)`) để định tuyến tới app sở hữu phiên,
  fallback `/opt/state/media.ctl`.
- App drawer dùng `vqe_scroll` (SCROLL|SCROLLBAR); cuộn giữ nguyên qua các
  lần refresh theo phút/pin trong `nova-shell.c`.
- Host preview không cần DRM: `tools/shell/host_shim.c` giả lập nova-ui
  (1080×2340) và `nv_present` ghi PPM ra `$NOVA_SHOT`. Chạy
  `bash tools/shell/preview.sh` (trong WSL) để build host và xuất
  `out/vqg-demo/shell-{lock,home,apps,control,recents,settings}.ppm`
  (chọn một màn bằng `SHELL_SCREEN=...`).
- Build device (aarch64 static) nằm trong `build/make_rootfs.sh` và trong
  `tools/build-ui.sh` → `out/ui/nova-shell`. `make_rootfs.sh` kiểm tra
  `usr/bin/nova-shell`, `usr/share/fonts/Roboto.ttf` và
  `usr/share/wallpapers/nova.jpg` trước khi đóng gói.
- Phạm vi: sáu màn shell (khoá, home, apps, Control Center, recents,
  settings cơ bản). Các màn chuyên sâu (Files/Drives, Gallery/Photo, Wi-Fi,
  OOBE/PIN, trình phát media) vẫn thuộc launcher cũ và mở được qua
  **Nova launcher**; cần chuyển dần sang cây VQE nếu muốn bỏ launcher cũ.

### 15.1 Bố cục theo Homo-OS (2026-12-11)

Home, khoá, status bar và app drawer dùng lại đúng bộ số của
`Homo-OS/homo/framework/ui/ios_metrics.c` (canvas tham chiếu **390×844**),
không dùng LVGL:

```c
static int hw(int v) { return v * SW() / 390; }  /* theo bề rộng */
static int hh(int v) { return v * SH() / 844; }  /* theo chiều cao */
```

| Thành phần | Số tham chiếu | Trên 1080×2340 |
|---|---|---|
| Status bar | cao 33, pad trái 20, giờ 16 px | 91 / 55 / 44 px |
| Wi-Fi / pin | ô vuông 23, pin 32, cách 6 | 63 / 88 / 17 px |
| Lưới app | 4 cột, icon 60, gap 32, dòng đầu 79, bước dòng 107 | 166 / 88 / 219 / 296 px |
| Dock | cao 82, cách đáy 20, lề 8, bo 39% cao | 227, mép 2058, lề 22 |
| Home bar | 134×5, cách đáy 8 | 371×13 |
| Khoá | đồng hồ 88, trên 150 | 243 px |

- Home không còn đồng hồ lớn/widget: chỉ lưới 4 cột (24 app/trang), chấm
  trang đều `hw(8)`, dock kính trắng `bg_opa 95` + viền trắng `opa 70`
  (giống `set_glass_panel(dock, 25, 95)` của Homo), icon dock cùng cỡ
  icon lưới, dưới cùng là home bar.
- Tile màu app lấy từ palette launcher Homo (`tint_for_app()`): điện thoại
  `0x1E8E3E`, tin nhắn/duyệt web/lịch `0x1A73E8`, mail/nhạc `0xD93025`,
  camera/cài đặt `0x5F6368`, ảnh/thời tiết/ghi chú `0xE37400`, terminal
  `0x202124`; bo góc 22% cạnh.
- Wallpaper gradient lấy mẫu từ Homo: `#1F4C92 → #2A70C6 → #3A96EF`
  (điểm 58% chiều cao chuyển sang màu thứ hai).
- App drawer dùng cùng lưới (icon `hw(60)`, bước dòng `hh(107)`) trong
  `vqe_scroll`; Control Center, recents và settings vẫn theo thang dp cũ
  (`SDP`) cho tới khi chuyển tiếp.
- Đã đối chiếu host preview (WSL) bằng phân tích pixel PPM: lưới 4×(*),
  tâm tile đúng màu, dock kính phủ trắng ~37%, home bar ở `y≈2305`,
  status bar có giờ/wifi/pin, khoá có đồng hồ lớn 243 px.
- Sau flash bản `1e80134a…` (2026-12-11), ảnh thật lấy từ máy qua
  `want_frame` (`out/frame-device.ppm`) cho kết quả khớp: dock kính
  `(128,181,238)`, icon app tint `(183,70,129)`, viền tile bo đối xứng
  (86–230 / 76–241 / 84–232 ở ba hàng) — stride 1088 px đúng, không shear.

### 15.2 Đồng bộ status bar, bàn phím, font và Control Center (2026-12-12)

- `tools/ui-kit/nova-status.c` là nguồn duy nhất cho dải trạng thái 24 dp:
  launcher, browser và app QEAF gọi `nv_status_collect()` + `nv_status_bar()`;
  shell VQE vẽ lại cùng thứ tự (giờ · pin/phần trăm · Wi-Fi · 4 vạch sóng).
  Chiều cao 72 px thay cho 91 px của bảng 15.1 ở dòng status bar.
- `tools/ui-kit/nova-kb.c` gom bàn phím Fluent và bộ gõ Telex cho launcher và
  browser; `draw_keyboard()`/`kb_tap()` chỉ còn là wrapper mỏng.
- `nova-ui.c` vẽ chữ bằng Roboto TTF qua stb_truetype, cache glyph theo
  (codepoint, px), blend alpha lên RGB565/XRGB8888; thiếu font thì quay lại
  font bitmap 8×16. Shell biên dịch với `-DNOVA_UI_NO_TTF` vì VQE đã có
  stb_truetype riêng.
- QEAF runtime chừa dải trên `nv_status_height()`, letterbox canvas 720×1560
  trong phần còn lại, vẽ status bar bằng `nv_status_bar()` và nuốt chạm bắt
  đầu trong dải đó; vòng lặp vẽ lại mỗi phút để cập nhật giờ.
- Control Center shell: tile Wi-Fi bật/tắt nhanh qua `IFF_UP` (kèm `udhcpc`
  khi bật), giữ nhấn mở app Wi-Fi; tile Bluetooth bật/tắt qua rfkill,
  giữ nhấn hiện trạng thái. Thanh sáng chỉ nhận kéo trong dải slider.

### 15.3 Hình nền và màn hình khoá kiểu Pixel (2026-12-12)

- Ảnh nền dùng chung cho shell VQE và launcher cũ: `shell_wallpaper()`
  (`shell_core.c`) decode `stb_image` một lần, thử
  `/opt/state/wallpaper.jpg` trước rồi tới `NOVA_WALLPAPER_FILE`
  (`/usr/share/wallpapers/nova.jpg`, cài bởi `build/make_rootfs.sh`).
  Ảnh mặc định là ảnh người dùng cung cấp, đã cover-crop đúng 1080×2340
  (JPEG, không EXIF xoay). `shell_wallpaper()` trả về **bản đã ghép sẵn**
  (cover-crop theo kích thước màn hiện tại + phủ theme + dải status) trong
  cache `wall_fit`, dựng lại khi đổi kích thước/theme; `base_screen()` đặt
  `vqe_image_rgba_opaque` cover toàn màn và hạ `root->style.bg_opa = 0` để
  frame clear (`memset`) thay cho việc vẽ nền root hai lần. Gradient Homo cũ
  giữ làm fallback khi thiếu ảnh.
- Độ đọc chữ trên ảnh (đã nướng vào cache): shell sáng phủ trắng `0xF4F7FB`
  opacity 135 toàn màn, dải status 40 dp phủ đen 30 (cả hai theme); launcher
  tối phủ đen 24 toàn màn + đen 36 dải status, sáng trắng 130 +
  `0xF4F7FB` 90. Đổi theme qua `shell_set_theme()` làm mất hiệu lực cache.
- Launcher cũ (`launcher.c`): `wall_load()` + `wallpaper()` giữ cache
  `wall_cmp` (cover-crop + tint, cùng công thức trên: tối đen 24 + đen 36
  dải status, sáng trắng 130 + `0xF4F7FB` 90) rồi `memcpy` từng hàng vào
  framebuffer; chỉ khi thiếu cache mới dùng `nv_blit_rgb` + `tint_rect`.
  Fallback gradient teal/blue. `draw_lock()` (màn hình chờ/khoá) và
  `draw_busy()` ("Please wait…") cũng dùng chính ảnh này thay cho nền
  `NV_BG` đặc; busy phủ thêm đen opacity 80 để log dễ đọc.
- Màn khoá shell theo ảnh tham chiếu Pixel: status bar **không** có giờ,
  nhãn "NovaLinux" bên trái; đồng hồ lớn canh trái `80·u` (u = cạnh/360,
  ~148 px cao trên 1080), ngày `15·u` ngay dưới; hai chip tròn `56·u` ở góc
  dưới (đèn pin trái → `A_TORCH`, camera phải → `A_CAMERA`), gợi ý
  "Vuốt lên để mở khóa" và home pill.
- `nova-shell.c` chuyển tap cho màn khoá (bỏ chặn cũ) để shortcut hoạt động;
  vuốt lên vẫn mở khoá qua `NV_GESTURE_SCROLL_UP` trong `gesture()`.
- Dung lượng pin: `nv_batt_capacity()` (`nova-status.c`) dùng chung cho shell,
  launcher, browser và app; QG trên violet tin bản ghi SDAM lúc tắt máy trong
  360 s sau reboot nên pin đầy (4.43 V, taper, dòng ~0) có thể hiện 14%.
  Khi pin "relaxed" (`|I|` < 150 mA) và số của gauge lệch với đường OCV của
  profile `LC_M6300_ATL4000mAh` (25 °C) ở hai đầu dải (≥95% hoặc ≤15%), UI
  hiển thị ước lượng từ OCV; giữa dải vẫn theo gauge. Sửa gốc nằm ở driver
  QG/DT (`qcom,ocv-timer-expiry-min`, sanity check shutdown OCV) — cần build
  lại kernel nếu muốn bỏ hẳn fallback.

### 15.4 Tốc độ vẽ và mở app (2026-12-12)

- Fast path trong VQE renderer: bỏ frame clear khi root phủ kín màn hình
  với `bg_opa 255`; màn có ảnh nền hạ `root->style.bg_opa = 0` để clear
  chạy `memset` (nhanh) thay vì vẽ nền root rồi bị ảnh phủ lên;
  `vqe__canvas_rect` ghi thẳng hàng trong (kể cả phần giữa của rect bo góc)
  khi alpha đặc, và blend nội tuyến theo hàng khi alpha < 255 thay vì gọi
  `vqe__put_px` từng pixel; ảnh 1:1 khai báo `vqe_image_rgba_opaque` được
  `memcpy` từng hàng.
- Wallpaper ghép sẵn một lần (15.3): mỗi frame chỉ còn `memset` clear +
  copy ảnh. Control Center chỉ phủ tối phần wallpaper còn lộ phía trên
  sheet thay vì cả màn hình.
- Đo trên host (WSL, 1080×2340, `gcc -O2`): pipeline nền cũ (clear + ảnh
  scale + blend từng pixel + tint) **37.4 ms/frame** → **1.9 ms/frame**;
  app drawer **5.5 ms/frame** (cuộn 5.3 ms/frame, chỉ `redraw()` không
  rebuild cây node), Home 8.9 ms, Control Center 13.2 ms.
- Hoạt ảnh mở app còn 220 ms (đóng 200 ms) thay vì 320/240 ms; app bàn
  giao (`nova-launcher`, `nova-browser`) vẫn fork/exec song song với hoạt
  ảnh nên không cộng dồn thời gian.

### 15.2 Ứng dụng hệ thống trong shell (2026-12-11)

Shell cũ chỉ đọc `/opt/apps` nên các app hệ thống của launcher cũ (Camera,
Gallery, Files, Music, Assistant, Wi-Fi, Recent, Phone, Messages…) biến
mất khỏi Home. Nay `shell_scan_apps()` chèn **11 built-in** trước app cài
thêm (`exec = "@builtin"`), đúng thứ tự launcher cũ:

`Phone, Messages, Camera, Gallery, Browser, Settings, Files, Music,
Assistant, Wi-Fi, Recent`

- Built-in có sẵn trong launcher (files, gallery, music, assistant, wifi,
  recents) được **bàn giao** bằng `fork` + `NOVA_START=<id>` →
  `/usr/bin/nova-launcher`; launcher đọc biến này trong `main()` và mở
  thẳng `SCR_FILES / SCR_GALLERY / SCR_MUSIC / SCR_ASSIST / SCR_WIFI /
  SCR_RECENTS / SCR_QUICK` (chỉ khi `/opt/state/oobe_done` đã có).
- Camera/Browser chạy binary riêng (`/usr/bin/nova-camera`,
  `/usr/bin/nova-browser`) rồi quay lại shell như app thường.
- Settings mở màn cài đặt của shell; Recent mở recents; Phone/Messages
  báo toast "không khả dụng" (chưa có telephony/IM).
- Để quay lại UI mới sau khi bàn giao, launcher có thêm dòng **Nova shell**
  trong Settings: `nv_ui_release()` + `execl("/usr/bin/nova-shell")`.
- Control Center: tile **Wi-Fi** mở màn Wi-Fi thật (thay toast), thêm tile
  **Trợ lý** mở assistant; hàng Wi-Fi trong Settings cũng mở màn Wi-Fi.
- Icon/tint bổ sung: assistant → `chip`/`0x7A5BD6`, Wi-Fi → `wifi`/
  `0x2A8FA8`, Recent → `recents`/`0x8158C8` (khoá `"wi"` khớp cả "Wi-Fi"
  và "wifi").



### 15.5 Trang chủ & widget theo video tham chiếu (2026-12-15)

- Widget cỡ trung bình nay nằm ở **đầu trang 0** (thay cho dải nhỏ ở đáy):
  Thời tiết (thành phố, nhiệt độ lớn, C:/T:, dự báo 5 giờ kế tiếp với icon
  nắng/mây) rồi Lịch (thứ + ngày lớn bên trái, lưới tháng mini bên phải,
  hôm nay vòng đỏ), mỗi thẻ có nhãn nhỏ căn giữa bên dưới
  ("Thời tiết"/"Lịch"/"Đồng hồ") đeo nền kính mờ để đọc được trên nền sáng.
  Bật/tắt trong Cài đặt → Tiện ích (`home_widgets` mặc định bật; `home_widget`
  chỉ đồng hồ). Các trang sau không có widget; lưới tính riêng số hàng của
  trang 0 (`rows0`/`per_page0`) và vị trí kéo-thả tính theo item thật.
- Dữ liệu thời tiết thật từ Open-Meteo (không cần khoá): `/usr/bin/weather-sync`
  ghi `/opt/state/weather` dạng `CITY/TEMP/COND/ICON/HI/LO/HOUR=`; tự chạy sau
  Wi-Fi có địa chỉ cùng `time-sync`, throttle 30 phút, `weather-sync --force`
  để cập nhật ngay. Vị trí đổi qua `/opt/state/weather_loc`
  (`lat,lon,Tên`, mặc định TP Hồ Chí Minh). Chạm widget Thời tiết cập nhật;
  chạm Lịch/Đồng hồ mở Ngày & giờ. Không có dữ liệu thì widget hiện
  "Chưa có dữ liệu".
- Dock có nền kính mờ (panel bo góc sau 4 icon), search pill thu gọn theo
  nội dung (chữ + chấm trang) ngay trên dock.
- Thư mục mở: nền wallpaper phủ tối + thẻ kính mờ chứa lưới app, tên thư mục
  lớn ở trên. Nhấn giữ thư mục có menu (Đổi tên / Đặt–bỏ mật khẩu / Giải tán);
  đổi tên là ô nhập pill kính mờ với nút × xoá và bàn phím hệ thống. Nhấn giữ
  vùng trống trang chủ mở menu tiện ích/tuỳ chỉnh như trước.
- Chưa làm theo video: chế độ sửa "rung" (Sửa/Xong + dấu − xoá) và Thư viện
  ứng dụng theo danh mục - Nova giữ mô hình nhấn-giữ: kéo để sắp xếp/thư mục,
  nhấn-giữ icon mở menu thông tin/gỡ cài đặt.
- Đã flash bản này qua recovery (boot `e9f00ee8…`, read-back VERIFIED,
  2026-12-15) và chụp khung hình thật từ máy: widget Thời tiết hiện dữ liệu
  thật của `/usr/bin/weather-sync`, Lịch đúng ngày/tháng hiện tại, dock kính
  và search pill đúng mẫu. Bàn phím đổi tên thư mục trước đây không hiện vì
  `kb_draw()` vẽ thẳng lên DRM bị lớp VQE ghi đè; nay vẽ bằng node VQE
  (`folder_kb_draw` theo hình học `kb_layout`/`kb_key_box`) và đã kiểm chứng
  gõ/xoá/lưu trên máy thật.

### 15.6 Widget Thùng chứa, một bàn phím cho toàn shell (2026-12-15)

- Menu Cài đặt → Tiện ích thêm mục **Thùng chứa** (`home_widget_folder`):
  hiện thẻ cỡ trung bình đầu trang 0 với thư mục đầu tiên của máy (tên +
  số ứng dụng + tối đa 8 icon đầu); chạm thẻ mở thư mục đó (kể cả màn PIN).
  Chưa có thư mục nào thì thẻ hiện hướng dẫn tạo bằng nhấn-giữ/kéo-thả.
- Shell VQE nay dùng đúng một bàn phím hệ thống: `vq_kb_draw_geo()`
  (screens_chrome) vẽ từ `kb_rows`/`kb_key_box` của nova-kb cho cả Wi-Fi
  (bỏ bảng `wk_*` riêng, giữ hình học đặt phím cũ qua `kb_geo` tự dựng) và
  thư mục (đổi tên/PIN, giữ handler `kb_hit` toàn cục). Đặc tả đầy đủ và
  prompt cho nhà phát triển QEAF: `docs/keyboard.md`, bản prompt đặt ở
  VQEAFEngine `docs/KEYBOARD_PROMPT.md`.

### 15.7 App Lịch & Thời tiết, sửa cơ chế treo trình duyệt (2026-12-15)

- Widget Lịch chạm mở **app Lịch** (`/usr/bin/nova-calendar`): tháng dương
  lịch với ngày âm nhỏ dưới mỗi ô (thuật toán Meeus GMT+7, kiểm chứng với
  Tết 2024/2025/2026 và 15/12/2026 = 7/11 Bính Ngọ), hôm nay vòng đỏ, màn
  ngày với danh sách sự kiện (`/opt/state/calendar/events`) và thêm sự kiện
  qua bàn phím hệ thống (tên + giờ HHMM, chạm 2 lần vào sự kiện để xoá).
  Widget Thời tiết chạm mở **app Thời tiết** (`/usr/bin/nova-weather`):
  danh sách thành phố (Hà Nội, Hồ Chí Minh, Đà Nẵng, Cần Thơ), màn chi tiết
  với nhiệt độ lớn, dự báo theo giờ và 7 ngày (cuộn kéo), dữ liệu thật từ
  `weather-sync` (đã bổ sung DAY/HUM/WIND). Lưu ý: enum action của widget
  phải nằm ngoài các khoảng ID của picker/múi giờ trong `vq_action()`,
  nếu không chạm widget sẽ bị hiểu nhầm thành đổi múi giờ.
- Trình duyệt không còn bị "out" khi vuốt đa nhiệm / mở Control Center:
  `shell_suspend()` thử khởi tạo lại DRM tối đa ~3 giây thay vì thoát ngay
  khi khởi tạo thất bại một lần, xả input tồn đọng (`nv_drain_input`) và
  quên pinch dở dang sau khi resume, khởi động lại screencast sau khi dừng
  phiên cũ; Back ở trang chủ mới và phím nguồn trong trình duyệt chuyển
  thành treo về Home thay vì thoát app. Shell luôn cấp `NOVA_SHELL_JOB`
  cho trình duyệt kể cả khi pipe handoff tạo không được. Đã kiểm chứng trên
  máy: vuốt đa nhiệm (trình duyệt ở trạng thái T, quay lại đúng trang YouTube
  cùng pid) và Control Center mở trên trình duyệt rồi quay lại bằng dock.
- UI trình duyệt giữ nguyên hình học/hit-test đã ổn định, chỉ làm mới bề
  mặt: ô tắt mới bo vuông (squircle) thay vì tròn, nút số thẻ tô nền.
- Icon Lịch & Thời tiết vẽ lại theo phong cách tile squircle pastel trong
  VPEPixel (`icon_calendar`/`icon_weather` trong `make_nova_app_icons.py`):
  Lịch = trang lịch trắng đầu đỏ + vòng ghim + lưới chấm với ô hôm nay đỏ
  trên nền kem; Thời tiết = mặt trời vàng sau mây trắng trên nền trời xanh.
  Hai icon này là tile art phủ kín ô (cờ `icon_tile` trong shell), không có
  nền tint phía sau. Cỡ chữ trong app Lịch (số âm, thứ trong tuần, tiêu đề
  ngày, hàng sự kiện, nút) và Thời tiết (tên thành phố, nút, dòng meta) đã
  tăng một nấc so với bản đầu.
- Thanh âm lượng hệ thống nay là HUD duy nhất trong nova-ui (`nv_poll` tự
  xử lý phím VOL± và chạm/kéo trên HUD, `nv_present` tự vẽ HUD sau cùng)
  nên mọi app dùng chung và không cần nối dây riêng; shell VQE cũng dùng
  chung cơ chế này (bỏ toast âm lượng riêng). Bản thu gọn là pill dọc mỏng
  với nắp loa, mức điền kèm glyph luồng đang chỉnh, dấu … để mở rộng và
  nút tròn tắt tiếng bên dưới; chạm pill mở panel ba luồng (Nhạc /
  Chuông-cuộc gọi / Báo thức, lưu ở `/opt/state/volume{,_call,_alarm}`,
  áp qua các chế độ của `volume-set`) với nút Im lặng và Không làm phiền
  (tắt luồng chuông/gọi). Khi app gọi tạo `/opt/state/call_active`, phím
  âm lượng tự chuyển sang luồng cuộc gọi.

### 15.8 Sheet USB khi cắm cáp + sửa responder MTP (2026-12-15)

- Cắm USB lần đầu sau khởi động shell sẽ hiện sheet "Sử dụng USB để" ở đáy
  màn hình: Sạc thiết bị này / Truyền tệp (MTP) / Truyền ảnh (PTP) /
  Gỡ lỗi USB (SSH) / Mở trình quản lý tệp, với dấu › ở chế độ đang áp dụng
  và nút Huỷ. Chọn chế độ gọi `/usr/bin/usb-mode` ở nền (nó dựng lại gadget
  configfs); PTP dùng cùng responder với PID 0x4ee2. Chọn gỡ lỗi lần đầu
  hiện hộp thoại "Cho phép gỡ lỗi USB?" với mã xác thực SSH của máy
  (SHA-256 của `/etc/machine-id`) và ô "Luôn cho phép từ máy tính này" -
  ghi `/opt/state/usb_debug_trusted`; chưa được tin thì `usb-mode debug`
  từ chối dựng gadget gỡ lỗi (ở boot rơi về sạc). Mặc định khởi động vẫn
  là tether để giữ SSH qua cáp cho phát triển.
- Tên thiết bị/thư mục trên PC: responder công bố model "NovaLinux violet"
  và thư mục bộ nhớ "Bộ nhớ trong" (StorageDescription) chứa Documents /
  Downloads / Music / Pictures / Videos từ `/opt/storage`. Ba lỗi giao thức
  đã sửa để Windows Explorer liệt kê được thiết bị: đọc FunctionFS theo
  packet nguyên vẹn (đọc thiếu byte trong packet làm mất tham số lệnh),
  layout DeviceInfo đúng chuẩn TinyUSB/libmtp (VendorExtensionID=6 sau
  StandardVersion, không còn hai mảng formats thừa và chuỗi version sai
  chỗ), GetStorageIDs có trường đếm, StorageInfo bỏ TotalObjects theo
  layout MTP 1.0 mà driver Windows đọc. Test host `tools/mtp/test_mtp.py`
  vẫn PASS.

### 15.9 Toàn bộ icon hệ thống dạng tile + firmware loa TAS2563 (2026-12-15)

- Toàn bộ 20 icon trong `make_nova_app_icons.py` (VPEPixel) đã vẽ lại theo
  phong cách tile squircle pastel của ảnh tham chiếu: nền gradient nhạt,
  vật thể bóng glossy ở giữa (điện thoại, bong bóng chat, ống kính, chong
  chóng ảnh, la bàn, bánh răng, thư mục, nốt nhạc, prompt terminal, đồng
  hồ, sổ ghi chú, pin bản đồ, thư, máy tính, túi cửa hàng, lưới ứng dụng,
  lịch, thẻ đa nhiệm, tia sáng trợ lý, cộng Lịch/Thời tiết đã làm trước).
  Shell gán tile art cho mọi builtin qua `builtin_tile_icon()` (tra bảng
  `nova_app_icons` theo id); app/game đã cài có icon riêng cũng vẽ tràn ô
  (không nền tint phía sau) ở lưới trang chủ, dock, ngăn ứng dụng và thẻ
  đa nhiệm.
- Sửa mất tiếng loa ngoài: codec TAS2563 (I2C 3-004c) đã probe nhưng thiếu
  `tas2563_uCDSP.bin` nên firmware timeout sau ~66 s và loa câm (tai nghe
  WCD937x vẫn có tiếng). Đã đưa file từ cây Lineage violet vào
  `rootfs-overlay/lib/firmware/`; sau flash, dmesg cho thấy
  `tas2563_load_default, ret = 0` ngay lúc boot và luồng phát qua
  `default` chạy qua codec đã lên nguồn.

### 15.10 Menu ⋮ của ứng dụng Tệp + giới hạn tên app (2026-12-15)

- Nút ⋮ góc trên-phải của NovaFiles mở panel neo góc phải gồm: Tạo thư
  mục (nhập tên bằng bàn phím hệ thống, kiểm tra rỗng/dấu `/`/trùng),
  Sắp xếp theo (trang con Tên/Ngày sửa/Kích cỡ, dấu accent ở mục đang
  chọn; lựa chọn lưu ở `/opt/state/files_sort`), Hiện tệp ẩn (toggle
  pill, lưu `/opt/state/files_hidden`) và FTP (toggle pill).
- FTP chạy bằng `tcpsvd + busybox-extras ftpd -w -A` trên cổng 2121,
  thư mục gốc `/opt/storage` (thư mục `/opt` nếu chưa có storage), không
  cần đăng nhập; tiến trình con chết theo ứng dụng Tệp (kill khi thoát
  app hoặc khi tắt toggle). Đã kiểm chứng từ PC: LIST/PUT/GET đúng cây
  thư mục MTP, tắt toggle thì cổng đóng ngay.
- Tên ứng dụng dài ở màn hình chính, ngăn ứng dụng và lưới app trong
  thư mục đều qua `vq_short_label` với ngân sách 12 ký tự tính cả dấu
  `...` (9 ký tự + …), đếm theo ký tự UTF-8 không cắt giữa ký tự.

### 15.11 Cân đối UI Tệp + chọn thư mục đích khi Di chuyển/Dán + toggle widget độc lập (2026-12-15)

- NovaFiles: hàng tệp 64dp → 56dp, tên tệp cỡ 3 → 4, meta cỡ 2 → 3,
  glyph trong ô tăng lên 2/3 ô; menu ngữ cảnh và menu ⋮ hàng
  48dp → 44dp với chữ cỡ 3 canh giữa; các nút bấm, segmented, breadcrumb,
  điều hướng đáy, toast, trạng thái trống và trình đọc văn bản
  (dòng giãn dp(20)) đều tăng cỡ chữ tương ứng để cân đối với diện tích
  nút nhấn.
- Di chuyển/Dán không còn nhập đường dẫn thủ công: menu ngữ cảnh mở bộ
  chọn thư mục dạng cây (chỉ liệt kê thư mục, hàng `..` lên thư mục cha,
  nút Huỷ/Chọn thư mục này ở chân màn hình, cuộn được, tôn trọng tuỳ
  chọn hiện tệp ẩn). Di chuyển chặn đích trùng thư mục nguồn và đích
  nằm trong chính thư mục nguồn.
- Widget trang đầu giờ bật/tắt độc lập từng loại trong Cài đặt → Tiện
  ích: Đồng hồ (`home_widget`), Thời tiết (`home_w_weather`), Lịch
  (`home_w_calendar`), Thùng chứa (`home_widget_folder`); Thời tiết/Lịch
  mặc định theo công tắc cũ `home_widgets`. Lỗi gốc: các mốc action
  A_DEV_BASE/A_BTDEV_BASE/A_TZ_BASE/A_WIDGET_BASE chỉ cách nhau 1 số
  nên action widget rơi vào khoảng múi giờ và bị xử lý thành đổi múi
  giờ; đã đặt khoảng cách 16/16/32 cho từng nhóm.

### 15.12 Nén/giải nén, thumbnail, mở nhạc/video, editor, PIN/ẩn tệp, sửa khoá màn hình khi thoát app (2026-12-15)

- Nén kiểu WinRAR trong NovaFiles: menu nhấn-giữ có Nén (.zip) (binary
  `zip` 3.0 trong rootfs), Nén (.tar.gz) và Giải nén cho
  .zip/.tar.gz/.tgz/.tar/.tar.bz2/.tar.xz. Giải nén vào thư mục cùng tên
  trong thư mục hiện tại; từ chối archive chứa đường dẫn tuyệt đối hoặc
  `..` (quét danh sách thành viên trước khi giải nén); nếu archive chỉ
  có một thư mục gốc thì nâng nội dung lên thư mục đích (kể cả lồng
  nhiều lớp) thay vì tạo thư mục lồng.
- Thumbnail: ảnh (.png/.jpg/...) giải mã bằng stb_image thu về tối đa
  256px và vẽ phủ kín ô; gói .qeapp/.vqea trích icon từ manifest.json
  (`icon`, thường là RGBA thô) bằng `unzip -p` — các icon này cũng hiện
  ở tab Yêu thích/Gần đây. Video dùng ô glyph phát, âm thanh dùng glyph
  nốt nhạc.
- Nhấn tệp: âm thanh mở /usr/bin/nova-music-player (binary mới trên
  nova-music-player lib: mpg123 remote cho MP3, aplay cho WAV, playlist
  theo thư mục); video mở /usr/bin/nova-video (trang HTML5 qua
  nova-browser app-mode); văn bản mở trình soạn thảo tích hợp trong
  NovaFiles (con trỏ theo chạm, nút Huỷ/Lưu, bàn phím hệ thống, lưu tại
  chỗ). Files nhả DRM trước khi chạy player và lấy lại với vòng thử
  tối đa ~15 giây khi player con thoát chậm; xoá after_app sót.
- Menu nhấn-giữ thêm: Ẩn tệp/Hiện tệp (đổi dấu chấm đầu tên) và Đặt mã
  PIN/Gỡ mã PIN. PIN lưu dạng băm FNV-1a của đường dẫn+PIN trong
  /opt/state/files_pins; tệp/thư mục có PIN hiện glyph ổ khoá và đòi
  nhập PIN trước khi mở trong phiên hiện tại (đúng PIN được miễn trong
  phiên). Đã kiểm chứng trên máy: đặt PIN, nhập sai bị từ chối, nhập
  đúng mở được editor.
- Sửa lỗi vuốt cạnh dưới đóng ứng dụng gây nháy sáng rồi vào màn hình
  khoá: thời gian chờ màn hình dùng đồng hồ đơn điệu thay vì giờ tường
  và được reset ngay sau khi shell_launch trả về (trước đây last_input
  đứng yên trong lúc app chạy cộng với bước nhảy giờ tường khiến vòng
  lặp đầu sau khi thoát app tự khoá). Đã kiểm chứng: timeout 30s, ở
  trong Files 35s rồi thoát — máy về trang chủ, không khoá.


### 15.13 Thư viện media Rust cho tệp cục bộ; widget thư mục nhiều cái; sửa bàn phím thư mục

- Tách hai đường phát media rõ ràng: **tệp lưu trên máy** dùng thư
  viện Rust native của OS (`tools/media-rs`, crate `nova-media`), còn
  **media trên web** trong trình duyệt dùng JS/HTML5 của Chromium như
  trước (trang web tự chứa `<video>`/WebAudio, trình duyệt không đi
  qua thư viện này).
- Nhạc (`nova-music-player`, Rust, tĩnh gnu): backend mpg123 remote
  (-R) cho MP3 và aplay PCM cho WAV, cùng ngữ nghĩa với thư viện C cũ
  (playlist theo thư mục, seek, repeat, position/duration thật từ
  mpg123). UI thẻ modal giữ nguyên mẫu tham khảo: nền ảnh bìa ID3 APIC
  (giải mã stb qua browser-ui, kể cả PNG) hoặc đen trơn + glyph nốt
  nhạc, tiêu đề • nghệ sĩ • album, sóng tiến trình, shuffle/prev/
  play/next/yêu thích. Danh sách yêu thích vẫn ở
  `/opt/state/music_favorites`.
- Video (`nova-video`, Rust, musl-dynamic): rootfs không đủ chỗ cho
  ffmpeg Alpine (closure ~50MB so với boot 64MB còn trống ~19MB) nên
  binary liên kết động musl và dlopen libavformat/libavcodec 63 +
  libswresample của FFmpeg 9 từ chromeroot
  (`/opt/chromeroot/usr/lib`, nằm trên userdata) qua
  `/usr/bin/nova-video` (script wrapper đặt LD_LIBRARY_PATH rồi exec
  `/usr/bin/nova-video-bin`). Layout struct FFmpeg lấy từ header 9.0
  đóng gói trong repo (`third_party/ffmpeg`) qua bindgen, khớp soname
  63 trên máy. Giải mã chạy ở luồng riêng; âm thanh qua swresample về
  stereo s16 với tốc độ `rate × speed` rồi ra `aplay -D default` (cùng
  đường âm thanh OS, HUD âm lượng điều khiển được). UI: chạm bật/tắt
  điều khiển, chạm đôi hai bên ±10s, thanh seek ở dưới, nút tốc độ
  0.5×–2×, điều khiển tự ẩn sau 3s, xoay theo displaymatrix của
  stream/frame. Pinch zoom đi qua `nova-media::convert`: mỗi pixel
  đích nội suy song tuyến trực tiếp từ plane YUV đã giải mã (kể cả
  NV12/P010/10-bit) nên phóng to không vỡ hình như upscale bitmap;
  kéo thả khi đã zoom để pan. Bản dựng cần zig cc làm linker musl
  (`/root/zigcc-aarch64.sh`) — make_rootfs tự chuẩn bị.
- Trang HTML5 cũ trong `tools/media/nova-video-player.c` không còn
  dùng cho tệp cục bộ (vẫn giữ trong repo cho tương thích API); Files
  mở video bằng binary Rust như nhạc, cùng cơ chế nhả/lấy lại DRM.
- Widget thư mục: thay một công tắc chung bằng danh sách thư mục đã
  ghim theo tên trong `/opt/state/home_widget_folders` (tối đa 3),
  mỗi thư mục một thẻ ở đầu trang 0 theo thứ tự đã lưu; trang Tiện
  ích liệt kê thư mục theo tên kèm công tắc ghim/bỏ ghim. Thẻ thư mục
  nhấn-giữ và kéo thả dọc để đổi thứ tự (lưu ngay khi thả), giống kéo
  biểu tượng ứng dụng. Chưa có file trạng thái thì công tắc cũ
  `home_widget_folder` ghim thư mục đầu tiên như trước.
- Bàn phím màn hình thư mục (đổi tên/PIN): bản trước bỏ qua phím Shift
  và phím 123/ABC nên không gõ được chữ hoa và không đổi được trang
  số khi đổi tên. Nay màn hình đổi tên dùng chung trạng thái
  trang/shift một lần/Telex như các màn hình khác (lưu
  /opt/state/kb_vi dùng chung); màn hình PIN mặc định trang số nhưng
  vẫn đổi trang được. Files cũng thống nhất shift một lần thay vì
  dính (như browser/editor).
- Đã kiểm chứng trên máy (binary Rust đẩy trực tiếp, trước khi flash
  bản tổng hợp): nhạc phát/tạm dừng/seek/yêu thích/chuyển bài tự động
  gồm cả WAV; video phát/tạm dừng/seek/nút tốc độ/ẩn điều khiển tự
  động; quit khi đang tạm dừng thoát sạch, Files lấy lại màn hình.
- Clipboard hệ thống dùng chung (2026-12-16): kho nhiều mục lưu bền ở
  `/opt/state/clipboard.d` (index + payload, xem `docs/clipboard.md`),
  thư viện `tools/ui-kit/nova-clipboard.{c,h}`; Files nối Sao chép/Dán
  tệp-thư mục-ảnh vào menu nhấn giữ + picker dán nhiều đường dẫn, editor
  có nút Sao chép/Dán và nhấn giữ sao chép dòng, hộp nhập một dòng có nút
  Dán, trình đọc nhấn giữ sao chép toàn bộ, trình xem ảnh nhấn giữ sao
  chép ảnh. Browser C/Rust ghi văn bản/liên kết/ảnh vào cùng kho (Rust
  qua FFI `vui_clip_*`); file legacy `/opt/state/clipboard` được đồng bộ
  để bản cũ vẫn đọc được.
- Cỡ chữ hệ thống trong Cài đặt → Trợ năng: 5 mức 85–150% lưu ở
  `/opt/state/font_scale`; `nv_text`/`nv_textw` và `shell_font` tự nhân
  theo mức (đổi mức áp dụng ngay cho shell, app nova-ui áp dụng từ lần
  khởi động sau).

### 15.14 Sửa Control Center: overlay, cử chỉ fullscreen, phần cứng (2026-12-16)

- Control Center được đặt trong viewport clip dưới status bar
  (`cc_view` trong `screens_system.c`, `vq_cc_set_reveal` đổi chiều cao
  viewport thay vì trượt node). Sheet bung từ trên xuống đúng chiều, không
  bao giờ che status bar; `vq_cc_touchable()` chặn chạm vào phần bị clip.
  Panel có bố cục 2 cột khi xoay ngang, đủ toàn bộ tile/slider/nút; màu
  chữ sheet dùng ink sáng cố định nên vẫn đọc được ở theme Sáng. Khi đóng,
  Control Center trả về đúng màn hình mở nó (`cc_prev_screen`), không luôn
  nhảy về Home.
- Cử chỉ: vùng capture S_CONTROL phủ toàn màn (kéo được knob sát mép phải),
  tự xử lý edge-back; `slider_hit()` kiểm tra cả toạ độ X nên tap vào tile
  cùng hàng (nhất là landscape) không hijack slider. Ngưỡng mở 30% / 500
  px/s, đóng 50% / 500 px/s; animation hoàn tất có redraw frame cuối và
  `cc_t0` dùng 64-bit. `apply_capture()` chạy sau `redraw()` để có hình học
  thật của `apps_view`/`settings_view`.
- Input layer (`nova-ui.c`): multi-touch kết thúc drag bằng `NV_EV_DROP`
  thay vì bỏ mất drop; cử chỉ thất bại đã di chuyển > slop không phát tap;
  theo dõi tracking-id chỉ finish khi hết ngón; scale trục cảm ứng theo
  `EVIOCGABS`; reset toàn bộ capture/gesture khi `nv_ui_release()`.
- Browser Rust fullscreen: vùng capture loại trừ strip trên (top-swipe mở
  Control Center) và strip dưới (Home/Recents) qua FFI mới
  `vui_status_strip`/`vui_gesture_strip`.
- Phần cứng: `nv_backlight()` đọc `max_brightness`, scale/clamp 0..4095 và
  bỏ ghi trùng; volume slider ghi state ngay và apply phần cứng bất đồng bộ
  qua debounce/throttle (`shell_set_volume`, `shell_async_tick`, timeout 2 s);
  Wi-Fi/BT scan/USB/deepsleep dùng `shell_run_bg()` thay `system()`;
  `shell_torch()` fallback LED trắng và không báo bật khi không có LED;
  `shell_bt_set()` kiểm tra hard-block; rotate retry/revert khi DRM init lỗi;
  mọi DRM dumb buffer được RMFB/DESTROY_DUMB + munmap khi
  `nv_ui_release()` (không rò rỉ qua rotation/chuyển app).

### 15.15 Copy/paste toàn hệ thống, bàn phím một nguồn & font scale (2026-12-16)

- **Clipboard nhiều mục dùng chung** (`nova-clipboard.c`, `/opt/state/clipboard.d`,
  24 mục TEXT/FILE/IMAGE/URI, dedup-to-front, legacy mirror): launcher, Files
  (tệp/thư mục/ảnh/văn bản), browser C, browser Rust và QEAF runtime cùng đọc
  ghi một kho. Files/browser C/browser Rust/QEAF mở lịch sử từ nút Clipboard
  trên toolbar bàn phím (`kb_clip_*` trong `nova-kb.c`); mật khẩu Wi-Fi và PIN
  không có nút Clipboard và bị chặn dán.
- **Shell VQE 1**: picker clipboard (`vq_clip_picker_*` trong
  `screens_chrome.c`) cho Wi-Fi (SSID/IP/mask/gateway/DNS) và đổi tên thư mục;
  toolbar bàn phím VQE (`vq_kb_draw_geo`) vẽ pill Clipboard, `x` đóng và mũi
  tên phân trang; tap picker được xử lý trước tap nền trong
  `nova-shell-vq.c`.
- **Browser Rust**: giữ lâu trên văn bản/ô nhập/link/ảnh → JS chọn từ hoặc cả
  ô nhập, app vẽ highlight + 2 handle kéo được + menu `Dán`; Copy/Cut/Paste
  ghi/đọc kho chung qua `vui_clip_*`/`browser_ui::clip_*`; field password/
  number không mở clipboard. Browser C có menu nhấn giữ copy link/text/ảnh/URL
  và dán URL.
- **QEAF ABI v8**: `qeaf-run` vẽ bàn phím OS overlay cục bộ (`qeaf_host.c`)
  dùng chung `nova-kb` + clipboard, phục vụ `qeaf_ime_request/poll/cancel`,
  `qeaf_clip_*`, `qeaf_font_scale_percent`; CodeEditor ABI v8 bỏ bàn phím tự
  vẽ, dùng toolbar soạn thảo riêng + OS keyboard + clipboard + font scale,
  nhấn giữ có highlight/2 handle/menu `CUT COPY PASTE ALL`.
- **Cỡ chữ hệ thống** (`/opt/state/font_scale`, 85–150%): `nv_text/nv_textw`
  và `shell_font` nhân cỡ; QEAF app nhân theo `qeaf_font_scale_percent()`
  (CodeEditor tự scale cả grid code và gutter; host preview không có bàn phím
  hệ thống thì IME request trả -1 và app degrade, không vẽ phím giả).
