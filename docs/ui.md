# NovaLinux UI — lưới bố cục, status bar, Control Center và cử chỉ

Launcher là chương trình trực tiếp DRM/KMS (`tools/launcher/launcher.c`), dùng
bộ kit `tools/ui-kit/nova-ui.c` cho framebuffer, vẽ chữ TTF outline (Roboto,
fallback 8×16), evdev và nhận diện cử chỉ. Toạ độ UI là pixel thật của màn
hình **1080×2340** (không scale lớp UI); double buffer + page flip có chờ
vblank sau mỗi lần flip nên không nháy. Font/cỡ chữ theo cài đặt OS: xem
[fonts.md](fonts.md).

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
| `BROWSER` | Trình duyệt tích hợp (fallback): thanh địa chỉ (sửa bằng bàn phím ảo), trang `about:nova` (trạng thái Wi-Fi/USB), nội dung render HTML thành text kèm màu CSS cơ bản; nút Go/Home. Shortcut **Browser** chạy app `nova-browser-c` (`tools/browser/`, không Chromium) khi có trong rootfs | Chạm thanh địa chỉ để gõ URL, Go để tải (`wget`), vuốt dọc để cuộn trang, Back về Home |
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

Nhận diện nằm trong NovaGesture Core
(`tools/ui-kit/nova-gesture.c/.h`) và được `nv_poll_raw()` /
`gesture_classify()` của `tools/ui-kit/nova-ui.c` dùng chung; QEAF runtime
(`tools/qeaf/src/qeaf-run.c`) cũng link NovaGesture và chuyển vùng biên cho
engine này. Điểm bắt đầu được chốt ở `SYN_REPORT` đầu tiên của lần chạm.
NovaGesture phân loại theo vùng biên; nếu touch không nằm trong vùng biên,
`nova-ui` mới dùng classifier giữa màn hình (page/scroll). Ngưỡng tính theo
`unit = min(SW, SH) / 360` từ **kích thước logic hiện tại**, nên khi xoay
màn hình các trục và vùng biên tự đổi chỗ (2340×1080 ↔ 1080×2340); đổi
kích thước gọi `ng_set_screen()` và reset cử chỉ đang dở:

| Cử chỉ | Điều kiện (dp × unit, clamp theo SW/SH) | Kết quả |
|---|---|---|
| Vuốt cạnh trái → phải | bắt đầu `x < edge_width` (30dp ≈ 90 px), `dx ≥ swipe_threshold` cạnh (73dp ≈ 219 px), `|dx| > 2|dy|` | `BACK` (luôn Back, giữ lâu vẫn Back) |
| Vuốt cạnh phải → trái | bắt đầu `x > SW - edge_width`, `-dx ≥ 219 px`, `|dx| > 2|dy|` | `BACK` |
| Vuốt dưới → lên | bắt đầu `y ≥ SH - bottom_height` (57dp ≈ 171 px), `dy ≤ -swipe_threshold` dưới (87dp ≈ 261 px), `|dy| > 2|dx|` | `HOME` |
| Vuốt dưới → lên rồi **giữ yên ≥ 350 ms** | vượt ngưỡng dưới rồi ngón tay đứng yên ≥ `recent_hold_ms=350` (dung sai 3dp; di chuyển tiếp tục reset đồng hồ) | `RECENTS` (báo live bằng `ng_peek()` trước khi nhấc tay) |
| Vuốt trên → xuống | bắt đầu `y < top_height` (50dp ≈ 150 px), `dy ≥ swipe_threshold` trên (80dp ≈ 240 px), `|dy| > 2|dx|` | `NOTIF` (mở Control Center overlay) |
| Vuốt ngang giữa màn hình | không bắt đầu ở vùng cạnh, `|dx| ≥ swipe_threshold` cạnh, `|dx| > 2|dy|` | `PAGE_NEXT` (trái) / `PAGE_PREV` (phải) nếu app/carousel không tiêu thụ vùng capture |
| Vuốt dọc giữa màn hình | bắt đầu ngoài top/bottom, `|dy| ≥ swipe_threshold` cạnh, `|dy| > 2|dx|` | `SCROLL_UP` / `SCROLL_DOWN` (nội dung/app xử lý) |

Thứ tự ưu tiên: vùng biên NovaGesture (Back hai cạnh / Home-Recents dưới /
Control Center trên) > vùng capture của app/shell (slider, danh sách, trang
kéo) > classifier giữa màn hình. Ở QEAF, chạm bắt đầu trong vùng biên mà
không thành cử chỉ được replay lại cho app/game; app/game tự quyết định
page/scroll cho touch bắt đầu giữa màn hình. `nv_ui_init()` và
`nv_set_rotation()` gọi `ng_set_screen(fb.w, fb.h)` sau khi DRM đổi
rotation; `nv_touch_map()` ánh xạ raw panel → logical display cho 0/90/180/270.
Các app giữ trạng thái (SIGSTOP + `after_app`) khi Home/Recents/Control;
khi resume sau khi xoay, `nv_ui_init()` lấy kích thước mới và vùng biên được
tính lại.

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
- `nova-browser-c` cũng đọc cùng kênh này khi đang mở: `tap`, `url <url>`,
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

## 8. Ứng dụng trình duyệt dự phòng (nova-browser-c) — ĐÃ GỠ 2026-12-23

> Phần dưới đây là mô tả lịch sử của app C đã bị loại khỏi ảnh. Trình duyệt
> của OS là Firefox tại `/opt/apps/org.mozilla.firefox/run.sh`; tile Browser
> của shell và action `browser` của launcher đều mở Firefox.

`tools/browser/` port engine WML/HTML của Qeafbrowser v1.7 (`wml.c`, giữ
nguyên logic parse/wrap) lên nền Linux native: front-end dùng nova-ui
(1080×2340, cảm ứng), tải trang bằng busybox `wget` (HTTP/HTTPS theo CA store
của hệ), lịch sử trang giữ trong RAM. App được build cùng rootfs và cài tại
`/usr/bin/nova-browser-c`; shortcut Browser của shell chạy app này. Trình
duyệt mặc định của OS là NovaBrowser (Gecko) trong `/opt/apps/novabrowser`.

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
- Icon ứng dụng (23 tile: phone/messages/camera/…/assistant, `iot` cho
  nova-iot, `ai` cho Nova AI và `wallpaper` cho ứng dụng Hình nền) là **ảnh bóng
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

Khi đã đặt PIN, màn khoá dùng **trang sáng Material** (đồng hồ/ngày ở trên,
tiêu đề “Nhập mật mã”, 4 chấm PIN, bàn phím pill trắng bo tròn) dùng chung
`vq_pinpad_draw()` / `vq_pinpad_hit()` với OOBE, màn tạo/đổi/xác nhận mật mã
Face ID và app gate (fallback PIN). Nhập đủ 4 số thì so SHA-256, sai hiện
“Sai mật mã - thử lại” 2 s và giữ màn khoá; backspace ở pill góc dưới phải,
ô dưới trái để trống. Chưa đặt PIN thì giữ hành vi cũ (tap để mở). Bedtime
mode vẫn tap-to-wake như trước.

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
  Icon ứng dụng 128×128 (`make_nova_app_icons.py`, 23 tile gồm cả `iot`,
  `ai` và `wallpaper`) là ảnh glossy full-colour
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
  `/usr/bin/nova-browser-c`) rồi quay lại shell như app thường.
- Settings mở màn cài đặt của shell; Recent mở recents; Messages báo toast
  "không khả dụng" (chưa có IM); Phone mở ứng dụng Điện thoại VQE
  (`S_PHONE`/`screens_phone.c`, bàn phím theo mẫu Material light).
- Để quay lại UI mới sau khi bàn giao, launcher có thêm dòng **Nova shell**
  trong Settings: `nv_ui_release()` + `execl("/usr/bin/nova-shell")`.
- Control Center: tile **Wi-Fi** mở màn Wi-Fi thật (thay toast), thêm tile
  **Trợ lý** mở assistant; hàng Wi-Fi trong Settings cũng mở màn Wi-Fi.
- **Nova AI (2026-12-18):** builtin mới `ai` tên **Nova AI**
  (`/usr/bin/nova-ai`, tile màu `ai` trong `nova_app_icons.h`); tile
  **Trợ lý** ở Control Center đổi nhãn **Nova AI** và `A_ASSIST` mở app `ai`
  (dự phòng `assistant`); `shell_icons.c` thêm alias `ai` → glyph
  `assistant`. Chi tiết `docs/nova-ai.md`.
- Icon/tint bổ sung: assistant → `chip`/`0x7A5BD6`, Wi-Fi → `wifi`/
  `0x2A8FA8`, Recent → `recents`/`0x8158C8` (khoá `"wi"` khớp cả "Wi-Fi"
  và "wifi").
- **Ứng dụng mặc định preload (2026-12-17):** app cài từ ảnh
  (`/usr/share/qeaf/preload/*.qeapp`, marker `/opt/state/preload/<id>`) được
  `shell_app_is_system()` (`tools/shell/shell_core.c`) nhận là app hệ thống:
  menu long-press không có "Gỡ cài đặt", trang Thông tin ứng dụng ghi
  "Nguồn cài đặt: Hệ thống" và ẩn nút "Gỡ cài đặt"; `qeaf-preload` cài lại
  nếu app bị xoá. App đầu tiên: **VQEAF Store** (`org.vqeaf.store`).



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
  **media trên web** trong trình duyệt (NovaBrowser/Gecko) dùng JS/HTML5 của
  trình duyệt như trước (trang web tự chứa `<video>`/WebAudio, trình duyệt
  không đi qua thư viện này).
- Nhạc (`nova-music-player`, Rust, tĩnh gnu): backend mpg123 remote
  (-R) cho MP3 và aplay PCM cho WAV, cùng ngữ nghĩa với thư viện C cũ
  (playlist theo thư mục, seek, repeat, position/duration thật từ
  mpg123). UI thẻ modal giữ nguyên mẫu tham khảo: nền ảnh bìa ID3 APIC
  (giải mã stb qua nova-ui-rs, kể cả PNG) hoặc đen trơn + glyph nốt
  nhạc, tiêu đề • nghệ sĩ • album, sóng tiến trình, shuffle/prev/
  play/next/yêu thích. Danh sách yêu thích vẫn ở
  `/opt/state/music_favorites`.
- Video (`nova-video`, Rust, musl-dynamic): rootfs không đủ chỗ cho
  ffmpeg Alpine (closure ~50MB so với boot 64MB còn trống ~19MB) nên
  binary liên kết động musl và dlopen libavformat/libavcodec 63 +
  libswresample của FFmpeg 9 từ `/opt/ffmpeg/lib` qua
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

### 15.16 Control Center overlay thật & thẻ media động (2026-12-17)

- **Không đóng app khi mở Control Center.** Cử chỉ vuốt xuống từ đỉnh
  (`NV_GESTURE_NOTIF`) ở mọi app giờ:
  1. app gọi `nv_save_backdrop()` (`tools/ui-kit/nova-ui.c`; FFI
     `nova_ui::save_backdrop`) ghi khung hình logic đang hiển thị
     (kích thước + pixel ARGB) vào `/run/nova_cc_backdrop`;
  2. ghi `/opt/state/after_app` = `control`, `sync()`, `nv_ui_release()`
     rồi `raise(SIGSTOP)` — tiến trình, state và media session vẫn sống;
  3. shell `shell_launch()` thấy `control`: bỏ `shell_anim_close()`, lưu
     app index vào `shell_cc_handoff_app`; main loop `nova-shell-vq.c`
     gọi `vq_cc_backdrop_load()`, `shell_rebuild()` ở reveal 0,
     `redraw()`, `apply_capture()`, rồi `cc_settle(vq_cc_height())` để
     sheet trượt xuống trên nền khung hình app. Backdrop được làm tối
     (fill đen 140) và panel đục hơn (`bg_opa=242`, strip status trên
     đục 242) khi có ảnh app để chữ Control Center không bị lem chữ app.
  4. Kéo lên/Back để đóng: `cc_anim_step()` đặt `shell_launch_no_anim=1`
     và `pending_launch = app` (nếu job còn stopped) thay vì trả về
     `cc_prev_screen`; `shell_launch()` bỏ cả `shell_anim_open()` và
     `shell_anim_close()`, nhả DRM, gửi `SIGCONT` cho đúng tiến trình app
     cũ. App tự re-init DRM rồi vẽ tiếp (Files/Music/Gallery/Camera/
     Calendar/Weather/Browser C/Rust, trình phát Rust, QEAF).
- **Files → trình phát media:** `play_external()` chờ con bằng
  `waitpid(..., WUNTRACED)`. Khi player top-swipe và tự SIGSTOP, Files
  ghi `control` rồi cũng SIGSTOP; lúc Control Center đóng, Files được
  đánh thức và gửi `SIGCONT` lại cho chính player đó (không giết/khởi
  động lại), nên quay lại đúng màn hình video/nhạc đang dở.
- **QEAF runtime:** `handle_events()` theo dõi touch bắt đầu trong dải
  status (trước đây bị nuốt) và nhận diện kéo xuống ≥240 px; đặt
  `g_control_handoff`, main loop lưu backdrop, ghi `control`, đóng input
  fds + nhả DRM + SIGSTOP; khi resume thì `nv_ui_init()`, khôi phục
  rotation landscape nếu cần, mở lại input và vẽ lại. App QEAF không bị
  destroy/restart.
- **Thẻ media động trong Control Center (`screens_system.c`):**
  - Bỏ hoàn toàn card tĩnh "Không có nội dung đang phát".
  - `cc_media_load()` đọc `/opt/state/media` (snapshot chuẩn do daemon
    `nova-media` ghi) và chỉ coi là active khi có `APP`, `ID`, `TITLE`
    và `STATE=play|pause` (loại file cũ/không có APP). Khi không active
    thì không dựng card, bố cục dồn lên; khi active hiện tiêu đề,
    "Nghệ sĩ · Album", dòng "Đang phát"/"Tạm dừng", icon `music`/`video`
    và icon trạng thái.
  - `vq_cc_media_poll()` so sánh snapshot mỗi vòng lặp khi Control
    Center đang mở (không lúc kéo/anim) và rebuild để card tự hiện/ẩn/cập
    nhật metadata; đóng phiên (app dừng/thoát/kill) → daemon ghi
    `STATE=none` → card biến mất ngay cả khi đang mở.
  - Producer: `tools/music/main.c` đọc ID3v2 (TIT2/TPE1/TALB) + fallback
    tên tệp, mở session `nova-music` qua `nova-media` (fallback ghi
    `/opt/state/media` có APP/ID nếu daemon vắng) và poll lệnh
    toggle/play/pause/next/prev; Rust `nova-music-player`/`nova-video`
    dùng module mới `nova_media::session::MediaSession`; Browser Rust
    (`app.rs::poll_media`) eval JS tìm `<video>/<audio>` đang phát, lấy
    `navigator.mediaSession.metadata`/`og:title`/hostname và công bố
    session `nova-browser`.
- **Đã test trên máy thật (2026-12-17, build `05eb011e…`):** card ẩn khi
  chưa phát; phát nhạc trong Music → vuốt xuống: app T (không thoát),
  sheet trượt trên frame Music, card hiện metadata; đóng sheet bằng vuốt
  lên: Music tiếp tục phát, cùng PID, `STATE=play`; kill phiên khi CC
  đang mở: card tự ẩn. Vuốt xuống/đóng trả lại app đúng PID đã test với
  Files, Gallery, CodeEditor QEAF, Browser Rust và video mở từ Files
  (trả lại chính player). Tap theme tile/kéo slider hoạt động sau khi mở
  CC từ app.
- **Nền phủ màu đục theo môi trường & tối ưu vuốt (2026-12-17):**
  - `vq_cc_backdrop_load()` không dùng trực tiếp ảnh app bán trong suốt
    nữa: chia ô 24 px lấy màu trung bình, làm mờ mạnh rồi pha với dải
    màu theme (`#2A2234→#161226` theme Tối; `#F3EEFB→#DED6EC` theme
    Sáng) tỉ lệ 22%/18%, phóng bilinear thành buffer **opaque 0xFF**
    cùng kích thước màn hình. `vq_build_control()` vẽ lớp này làm nền
    duy nhất (bỏ scrim/top strip thủ công), status bar dùng ink sáng ở
    theme Tối và ink tối ở theme Sáng (`vq_status_bar(root, ...)`); đổi
    theme lúc đang mở tự nạp lại nền. Nhờ vậy kể cả lúc kéo dở sheet chỉ
    thấy nền màu mờ đồng bộ, không lem chữ app.
  - Cache hiệu năng trong `nova-shell-vq.c`: `cc_frame` lưu khung Control
    Center mở full dựng một lần offscreen (`cc_cache_build` tắt flush,
    `vqe_display_set_flush(disp,NULL)`), `shadow` lưu khung đang ghép.
    `cc_present_reveal()` chỉ copy **các hàng chênh** giữa chiều cao cũ
    và mới (từ `cc_frame` hoặc nền `vq_cc_base_pixels`) rồi `present()`;
    khi mở full dùng thẳng `cc_frame`. `cc_set()` (kéo dở/đóng), mọi
    frame `cc_anim_step()` và `cc_build_and_show()` đều đi đường nhanh;
    VQE chỉ rebuild một lần khi mở/đổi nội dung (`cc_cache_capture()`
    sau `redraw()`). Kéo slider dùng `vq_cc_slider_fast_update()` trong
    `screens_system.c`: khôi phục dải card sạch (nền pha panel + card
    trắng 20) và vẽ track/fill/knob bằng SDF anti-alias trực tiếp vào
    `cc_frame`, không gọi VQE redraw.
  - Đo trên máy: `redraw()` Control Center đầy đủ ~66,7 ms/frame
    (`debug perf`), nên trước đây ~15 fps; đường cache chỉ còn copy vài
    hàng thay đổi + present (bị giới hạn bởi vblank, mục tiêu 60 fps)
    và slider cập nhật <1 ms phần vẽ. Kiểm chứng build `4d6a0717…`: kéo
    dở sheet thấy nền mờ không chữ, kéo slider cập nhật đúng và không
    lệch màu, đóng trả lại Files cùng PID; theme Tối/Sáng đều đúng màu
    nền/status ink.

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
- **Browser C**: giữ lâu trên văn bản/link/ảnh/URL → menu nhấn giữ với
  Copy/Cut/Paste ghi/đọc kho chung qua `vui_clip_*`; dán URL vào thanh địa chỉ.
- **QEAF ABI v8/v9**: `qeaf-run` vẽ bàn phím OS overlay cục bộ (`qeaf_host.c`)
  dùng chung `nova-kb` + clipboard, phục vụ `qeaf_ime_request/poll/cancel`,
  `qeaf_clip_*`, `qeaf_font_scale_percent`; ABI v9 bổ sung socket IPv4 TCP/UDP
  do host mở (`net.internet`, bảng `qeaf_app_api_v9`). CodeEditor ABI v8 bỏ bàn phím tự
  vẽ, dùng toolbar soạn thảo riêng + OS keyboard + clipboard + font scale,
  nhấn giữ có highlight/2 handle/menu `CUT COPY PASTE ALL`.
- **Tệp / cài đặt `.qeapp` (Android-style)**: `qeaf-install` gọi
  `/usr/bin/qeaf-verify` trước khi giải nén (ZIP an toàn, HMAC-SHA256 +
  Ed25519 `PUBLISHER.SIG`, manifest/id/version/icon/arch/ABI/module); gói sai
  kiến trúc (vd. x86_64) bị từ chối `ARCH_UNSUPPORTED` thay vì cài xong mới
  lỗi; cập nhật phải cùng publisher fingerprint và không hạ version. Không
  giới hạn kích thước gói/số entry, staging `/opt/state` (ext4) rồi rename
  sang `/opt/apps/<id>`, giữ `data/`, lưu metadata ẩn `.qeaf-install`; Files
  hiện màn hình xác minh/cài đặt, **màn hình lỗi** (mã lỗi + thông báo + nút
  Đóng/Thử lại) và màn hình thành công; Browser cài bất đồng bộ với màn hình
  tiến trình/lỗi riêng. Files vẫn lấy icon cho gói `.qeapp`/`.vqea` lớn
  >32 MiB; thông tin NovaFiles hiển thị QEAF ABI v9.
- **Cỡ chữ hệ thống** (`/opt/state/font_scale`, 85–150%): `nv_text/nv_textw`
  và `shell_font` nhân cỡ; QEAF app nhân theo `qeaf_font_scale_percent()`
  (CodeEditor tự scale cả grid code và gutter; host preview không có bàn phím
  hệ thống thì IME request trả -1 và app degrade, không vẽ phím giả).

### 15.17 Chuẩn hóa cử chỉ đa hướng, xoay màn hình & giữ trạng thái app/game (2026-12-17)

**Chẩn đoán các khoảng trống đã sửa**

1. NovaGesture đo thời gian giữ từ lúc vượt ngưỡng nên vuốt chậm liên tục
   vẫn thành Recent Apps; nay đo từ lần di chuyển cuối (slop 3dp) và
   `ng_peek()` báo live 350 ms. Cạnh giữ lâu trước đây thành App Switch;
   theo luật hai cạnh luôn Back.
2. `nova-ui.c` và `qeaf-run.c` dùng hằng pixel cứng (170/90/150/240/260/220)
   không theo kích thước xoay. Nay mọi vùng lấy từ `ng_edge_width()`,
   `ng_top_height()`, `ng_bottom_height()`, `ng_commit_distance()`,
   `ng_hold_ms()`; `nv_ui_init()`/`nv_set_rotation()` gọi `ng_set_screen()`
   và reset state khi đổi SW/SH.
3. QEAF đọc evdev riêng, không link NovaGesture, không có Recent Apps, Home
   làm thoát app (`g_exit=1`), chỉ chặn dải status và chuyển cảm ứng cạnh
   cho game. Nay QEAF link `nova-gesture.c`, scale trục theo `EVIOCGABS`,
   map `nv_touch_map`, xử lý top/bottom/side theo luật, suspend giữ nguyên
   handle khi Control/Home/Recents, replay chạm vùng biên không thành cử chỉ.
4. Các app C (Files/Gallery/Camera/Calendar/Weather/Music) và trình phát
   Rust thoát/terminal khi Home/Recents nên không giữ trạng thái; nay
   suspend `home`/`recents`/`control` và resume cùng PID. Files truyền đích
   `after_app` của trình phát con và `SIGCONT` đúng tiến trình con.
5. Shell VQE: (a) `vq_build_control()` không reload backdrop khi xoay →
   đã kiểm tra kích thước ảnh; (b) Control Center edge Back đứng sau kiểm
   tra slider và chỉ xử lý DRAG → chuyển lên ưu tiên trước, xử lý cả DROP
   origin→release; (c) Home top-swipe bị mất nếu DRAG bị gộp/còn ít mẫu →
   quyết định mở theo vị trí nhấc tay thực tế + fallback DROP; (d) danh
   sách Apps/Settings có fallback cuộn khi chỉ có DROP.

**Kịch bản test (đã chạy trên máy thật; phạm vi ghi chú bên dưới)**

Phạm vi đã chạy thực tế: Files đầy đủ ở portrait và landscape (Back hai
cạnh, Home, Recents giữ 350 ms + resume đúng PID, top-swipe CC, Back cạnh
đóng CC ở landscape, resume Files); QEAF CodeEditor ở portrait (top-swipe
CC + đóng CC resume cùng PID, Home, Recents, Back key); Home top-swipe mở
CC ở landscape; đổi trang ngang ở Recents portrait; cuộn dọc trong Files
portrait. Các luật xoay/2340×1080 còn lại được phủ bởi 35 check
`test_gesture.c` và phép đo cảm ứng thật trên shell/Files landscape.

| # | Thao tác | Kỳ vọng |
|---|---|---|
| 1 | Trong Files mở từ Home: vuốt cạnh trái → phải | Back đóng Files về Home; không nhầm Home/Recents |
| 2 | Mở lại Files: vuốt cạnh phải → trái | Back; giữ lâu trên cạnh vẫn Back |
| 3 | Vuốt đáy lên nhanh | Home; app dừng (`T`) vẫn sống; mở lại đúng PID/trạng thái |
| 4 | Vuốt đáy lên rồi giữ yên ≥350 ms (kể cả vuốt chậm liên tục rồi nhấc) | Recents; app `T`; chọn thẻ resume đúng PID; vuốt chậm không giữ → Home |
| 5 | Top-swipe xuống khi Files (portrait + landscape) hoặc QEAF CodeEditor (portrait) đang mở | Control Center overlay hiện, app/game `T` không bị đóng; backdrop đục |
| 6 | Trong Control Center: vuốt cạnh trái/phải (portrait + landscape), hoặc vuốt lên | Đóng sheet, resume app/game cùng PID; slider vẫn kéo được |
| 7 | Ở Home/Recents vuốt ngang giữa (không ở vùng cạnh) | Đổi trang Home/Recents; không kích hoạt Back |
| 8 | Trong Files/QEAF vuốt dọc giữa | Cuộn nội dung/app xử lý; không về Home/log Recents |
| 9 | Xoay qua Control Center/`shell_rotate` rồi test lại 1–8 | Vùng biên đổi trục đúng SW/SH mới; `rot` cập nhật; app resume kích thước mới |
| 10 | Chạm/ngắn trong vùng cạnh ở QEAF | Không thành Back/Home; replay xuống app/game (kiểm bằng unit + logic QEAF; Back QEAF trên máy không làm thoát app) |

### 15.19 Ứng dụng Tệp: long-press copy/paste tệp & thư mục qua clipboard (2026-12-17)

- **Nhấn giữ trên nền trống** trong danh sách `TAB_FILES`/`TAB_DL` (kể cả
  thư mục rỗng như `/opt/wallpaper`) mở menu nền gồm `Dán <tên trong
  clipboard>` (khi clipboard hệ thống có entry FILE/IMAGE), `Thư mục mới`,
  `Hiện/Ẩn tệp ẩn`. Nhấn giữ trên một hàng vẫn mở menu đầy đủ của mục đó
  (trong đó `Dán` cũng dán trực tiếp vào thư mục đang mở).
- **Dán trực tiếp**: `CTX_PASTE` gọi `paste_clipboard_to(cwd)` thay vì mở
  màn hình chọn thư mục đích; `Move` vẫn dùng picker. Clipboard dùng chung
  `nova-clipboard` nên copy ở `/opt/storage/...`, `/opt/state`, ... rồi sang
  `/opt/wallpaper` hoặc bất kỳ thư mục nào Files duyệt đều hoạt động; ảnh,
  tệp thường và thư mục đều hỗ trợ.
- **An toàn dữ liệu**: `copy_path()` xử lý symlink, giữ mode file/thư mục,
  kiểm tra lỗi ghi; `path_inside()` chặn dán thư mục vào chính nó/con của nó;
  `unique_dest_path()` tự đổi tên `tên (1).ext` khi trùng tên (không ghi đè).
- **Kiểm thử:** cross-compile aarch64; trên máy thật clipboard chứa ảnh từ
  `/opt/storage/Wallpaper`, file `/opt/wallpaper/27d09c6abc3438dc32e152d19d9a3dc4.jpg`
  xuất hiện và `sha256sum` khớp nguồn; menu ngữ cảnh hiển thị `Dán ...` từ
  clipboard. Build/flash: boot `ade5c8ed...`, recovery `9270b809...`,
  `nova-files` `bd2de5e9...`.

**Bản build cuối đã flash (`VERIFIED`)**: boot `ade5c8ed58d01ba2b52f11762d77d05a2b0d9b5564f646d1e2bde5ee18592816`,
recovery `9270b809a7c510f26d424675d8fa82a60258902d4aa04db8c9a63c69b2149aef`,
`/usr/bin/nova-shell` `9d9d433488d786c223ff99ee738da2bf94878b33a6370ebbc3bbea59a32fd206`,
`/usr/bin/qeaf-run` `990dab1e30257e2953ee0dfe74cde70492ed881abbd3d30f0b779eb2f9439e81`,
`/usr/bin/nova-files` `bd2de5e96f73e1ecde3313c29c2b80f543a7dc6421332a085a3461158b95909f`.
Thiết bị sau test đã khôi phục sạch: `rotation=0`, `screentimeout=60`,
`brightness=3679`, `font_scale=100`, `theme=dark`, `deepsleep=0`, không còn
tiến trình test/backdrop/media tạm.

### 15.18 Hoạt ảnh mở app/game theo mô hình Homo-OS (2026-12-17)

Tham khảo `D:\os-system\Homo-OS\homo\framework\desktop.c`
(`app_transition_step`, `app_transition_path`) và
`homo\platform\linux\fb_transition.c`:

- **Mở:** thẻ trắng bo góc mọc từ đúng rect icon được chạm (node VQE
  `vq_app_tap()` → `shell_anim_origin()`), phủ toàn màn hình trong
  **320 ms**, ease-out cubic `1024 - (1024-t)^3/1024^2`. Bán kính góc giữ
  `icon*22%` đến khi còn ~15% tiến độ (eased) rồi vuông dần về 0 khi chạm
  mép màn hình, giống `edge_distance * APP_CORNER_RADIUS / 160`.
- **Đóng:** thẻ thu từ toàn màn hình về đúng icon trong **250 ms**, bán kính
  góc tăng sớm (đảo chiều), frame cuối trả ảnh nền Home (không vẽ thêm icon
  trắng), tương tự nhánh `reveal_target` của Homo-OS. Nền Home được chụp
  một lần lúc mở (`tsnap`).
- **Vẽ góc bo:** `fill_card()` trong `tools/shell-vq/nova-shell-vq.c` dùng
  coverage ngang + blend trắng với nền XRGB (anti-alias), không còn bậc
  thang như bản cũ. Kích thước icon lấy từ node: Home/Apps pad 8dp + nhãn,
  thư mục 56dp pad 4dp/side, dock 60dp; fallback icon 60dp quanh điểm chạm
  cho Recents/widget.
- **Kiểm tra:** build cross + hot-swap shell trên máy thật; tap icon Files
  mở app với animation (process lên bình thường), kill app chạy animation
  đóng về Home, không crash. Các luồng Control Center/Home/Recents/gesture
  giữ nguyên.


### 15.20 Ứng dụng Hình nền & hình nền động (2026-12-17)

- Built-in `wallpaper` ("Wallpaper") trong `BUILTINS[]` mở
  `/usr/bin/nova-wallpaper`; icon dùng tile màu `wallpaper` (VPEPixel,
  `nova_app_icons.h`), glyph `wallpaper` (0xE1BC) chỉ còn là fallback.
- `nova-wallpaper` quét `/opt/storage` (tối đa 3 cấp), `/opt/Pictures`,
  `/opt/Movies`, `/opt/wallpaper`, `/opt/wallpapers`, `/opt/state/DCIM`,
  `/opt/Download`, `/opt/Downloads`; hiển thị thumbnail ảnh, chi tiết với
  preview cover-crop và 4 lựa chọn: Hình nền, Hình nền động, Hình nền màn
  hình chờ, Hình nền động màn hình chờ. Cài ảnh tĩnh ghi đè tệp tĩnh và xoá
  gói động cùng slot; ảnh động dùng Ken Burns 540×1170/8 fps/48 khung; video
  dùng `/usr/bin/nova-livewall` (`pack` hoặc `still 1080×2340`) rồi
  `rename()` nguyên tử. Chi tiết định dạng NVLP và kiến trúc xem
  [`wallpaper.md`](wallpaper.md).
- Shell: `shell_wallpaper()` có 2 slot (0 Home, 1 Lock), ưu tiên gói động
  `/opt/state/[lock_]wallpaper_live.pack` (mmap RGB565 → ARGB double buffer)
  rồi ảnh tĩnh `/opt/state/[lock_]wallpaper.jpg`; lock fallback về home.
  `stb_image` bỏ giới hạn JPEG-only để nhận PNG/BMP/GIF. Cache fit/cover/
  home-bg/dim đều theo `shell_wallpaper_generation()`; vòng lặp chính tick
  `shell_livewall_tick()` ở Home/Lock, `nv_wait` 40 ms khi có animation.
  `shell_launch()` gọi `shell_wallpaper_reload()` sau khi app trả quyền về.
- Đã test máy thật: UI list/detail/busy/done với ảnh và video, cả 4 chế độ
  cài đặt, frame Home/Lock động thay đổi theo thời gian, frame tĩnh giống
  nhau, Back gesture và Home suspend/resume giữ nguyên trạng thái/PID; xem
  bằng chứng trong `CHANGELOG/2026-12-17.md`.


### 15.21 Kéo thả biểu tượng Home Screen, Jiggle Mode, edge scroll & lưu layout (2026-12-18)

- **Mô hình layout:** `tools/shell-vq/screens_home.c` lưu vị trí tường minh
  `(page,row,col)` cho từng app chưa vào thư mục và tile thư mục trong
  `/opt/state/home_layout` (dòng `page row col <app-id | @folder:name>`), fallback
  tuần tự cho item mới; vẫn ghi `/opt/state/home_order` theo thứ tự trang để
  tương thích. `home_bg_image()` ghép plate theo layout và cache theo
  `home_layout_gen`; `home_grid()`/`vq_home_pages()` lấy số trang từ model.
- **Jiggle/Edit mode:** nhấn giữ icon rồi kéo bật `home_edit_mode` (icon rung
  ±`SDP(1)` nhịp 90 ms, nút **Xong** góc trên phải); chạm Xong/vùng trống hoặc
  cử chỉ Back thoát; chạm icon bị nuốt khi đang sửa; rời Home tự thoát. Menu
  ngữ cảnh có “Sửa trang” (menu trống) và “Sắp xếp màn hình” (menu icon/thư mục)
  để vào edit mode. `home_locklayout` vẫn chặn kéo.
- **Lift/Drag shadow:** icon kéo phóng to 118%, 3 lớp bóng đen mờ, vẽ trên cùng
  (kẹp trong màn hình); ô đích có khung preview accent; khi gộp thư mục có chip
  “Gộp vào thư mục”.
- **Edge scroll:** vùng biên 28 dp (kẹp 16–40 dp), giữ 450 ms để chuyển trang
  trái/phải; mép phải ở trang cuối tạo thêm trang trống (tối đa 16 trang); có
  thanh chỉ báo accent ở mép. `vq_home_anim_tick()` chạy mỗi vòng main loop
  (40 ms khi sửa/kéo) nên dwell hoạt động cả khi ngón tay đứng yên.
- **Reflow/slot preview:** cùng trang dồn chuỗi icon giữa ô nguồn và ô đích
  (chèn kiểu shift), ô đích trống đặt trực tiếp; khác trang đẩy icon ô đích về
  ô nguồn cũ; thả ngoài lưới khôi phục snapshot. Thả hợp lệ ghi vị trí mới,
  tính lại số trang, lưu layout và invalidate cache.
- **Thư mục:** giữ 1000 ms trên icon app khác → tạo thư mục (`vq_folder_create`,
  đã sửa kiểm tra trùng tên theo `FOLDER_DIR/<name>.list`); thả lên tile thư mục
  → thêm app vào thư mục (`vq_folder_add`); `vq_home_layout_folder_renamed()`
  cập nhật khóa `@folder:` khi đổi tên.
- **Debug/test:** shell debug có `drag x y`, `drop x y`; đã test thật reorder,
  jiggle, edge scroll trái/phải, tạo trang mới, cross-page occupied, gộp thư
  mục, lưu layout qua restart và vtouch chạm thật — xem
  `CHANGELOG/2026-12-18.md` mục 00:43.

### 15.22 Tối ưu phát video local: FPS, chuyển YUV đa luồng, nhịp khung hình & vqeafengine-plyr (2026-12-18)

- **Đo baseline** (video 1280×720 30 fps 40,9 s H.264+AAC, fit 1080×608):
  chỉ **3,6 fps**, convert YUV→RGB **233 ms/frame** (float bilinear lặp lại
  clamp/format + zero-fill mỗi frame), vẽ ~196 ms/frame, `draw()` chạy mỗi
  vòng lặp kể cả không có frame mới, aplay underrun ~250 ms lặp lại; decode
  FFmpeg auto 8 thread tranh CPU với UI/scaler trên máy 6 CPU khả dụng.
- **`nova-media::convert`** (`tools/media-rs/crates/nova-media/src/convert.rs`):
  fast path fixed-point LUT 256-entry cho YUV420P/YUVJ420P/NV12/NV21
  (rotation 0), bilinear luma + chroma nearest khi fit/downscale (bilinear khi
  zoom >1.25×), x-map luma/chroma theo view; output Vec dùng lại không zero-fill;
  frame lớn chia hàng động 8 hàng cho 4 worker (`available_parallelism().saturating_sub(2)`).
  Fallback float bilinear giữ cho packed/10-bit/rotation 90/180/270.
- **`vui_blit`** (`tools/media-rs/native/vui.c`): fast path copy thẳng
  framebuffer khi `sw==w && sh==h` (RGB888→XRGB/RGB565), không qua phép chia
  toạ độ nguồn từng pixel của `nv_blit_rgb`.
- **Nhịp phát** (`crates/nova-video/src/main.rs`): kênh video bounded 6 slot
  FIFO theo epoch (`poll_frame()` không xả bỏ frame tương lai); UI queue cục bộ
  6 frame, chọn frame mới nhất đã đến hạn theo đồng hồ wallclock neo tại pts
  frame đầu/cuối mỗi pause/resume/seek/đổi tốc độ, lead 15 ms, drop frame trễ;
  `nv_wait` tới deadline frame kế tiếp (tối đa 16 ms). RGB cache + `video_dirty`
  chỉ convert khi frame/zoom/pan đổi; chỉ `draw` khi có frame mới hoặc chrome/
  timer đổi; khi chrome ẩn & rect video không đổi chỉ blit đè vùng video
  (`need_clear` xoá màn hình khi chrome ẩn lần đầu hoặc rect đổi); black fill
  dùng `memset` vector hoá trong `nova-ui.c`. Thanh tua cập nhật 100 ms khi
  hiện, auto-hide 3 s.
- **Decoder/audio** (`crates/nova-media/src/player.rs`, `video.rs`):
  `thread_count=3` mặc định (`NOVA_VIDEO_THREADS=1..4` để debug, audio=1);
  kênh audio speed sửa đúng: aplay giữ rate native, swresample
  `out_rate = native×100/speed` (trước đây đổi cả aplay rate nên tốc độ audio
  thực tế luôn 1×); decode thread giữ frame khi kênh đầy nhưng vẫn poll
  seek/stop; pause dừng decode, seek khi pause decode tới frame đích và không
  đẩy audio vào aplay đang dừng; seek lọc preroll trước target
  (`discard_before = target − 25 ms`) cho cả video/audio; hết video giữ decoder
  sống chờ replay/seek.
- **Thư viện `vqeafengine-plyr-0.1.0.vqe`** (`D:\desktop-webapps\VQEAFEngine\dist\vqe`):
  gói `org.vqeafengine.plyr` sha256 `6222f1c4…` là model/state machine
  (port Plyrio) — media types, 12 controls bitmask, subtitles/quality,
  transport, speed, controls visibility, event queue, `format_time`; **không**
  decode/render video. Vendor nguyên văn `src/plyr.rs` (sha256 `345f4cb6…`)
  vào `crates/nova-video/src/plyr.rs`, dùng `Player::new/initialize/ready/
  play/pause/seek_to/set_duration/set_speed_milli/update_position/ended/fail/
  set_controls_visible/next_event` đồng bộ với decoder; decode/render vẫn là
  FFmpeg + nova-ui native.
- **Đo sau tối ưu**: headless decode+convert toàn bộ 1227 frame
  (`examples/pipeline_bench`): decoder 1/2/3/4 thread → decode
  15,27/4,78/2,01/1,86 ms, convert 6,54/7,10/7,64/8,05 ms, combined
  22,95/13,05/**10,84**/11,11 ms (43,6/76,6/**92,2**/90,0 fps tiềm năng) → chọn
  mặc định 3 thread. UI thật: 5,06 s → **fps_1s=29.99, fps_avg=29.43,
  presented=149, drops=0, conv_avg=8.79 ms, draw_avg=25.53 ms**, không còn
  underrun aplay. Tương tác: pause `state=2` đứng vị trí; resume
  `fps_1s=29.99`, drops=0; seek khi pause đổi pos 20776 ms rồi resume phát tiếp
  29.99 fps; seek gần cuối → `state=0`, `pos_ms=40900`; replay → `state=1`,
  `pos_ms≈800`; nút tốc độ → aplay log `Rate 44100 Hz` (rate native).
  Còn hạn chế: preview tức thời khi seek lúc pause chưa xác nhận (phụ thuộc
  GOP), tốc độ >1× kèm chrome hiện có thể bỏ frame, rotation 90/270 dùng
  fallback float.

### 15.23 Thư viện thành phần UI hệ điều hành `.vqe` (status bar, keyboard, clipboard, gesture, ui) (2026-12-18)

- Tách các thành phần dùng chung khỏi từng binary: `tools/ui-kit/` là nguồn chuẩn,
  `tools/vqe-os/vqe_os.py` đóng gói thành `.vqe` (`org.novalinux.clipboard`,
  `gesture`, `ui`, `statusbar`, `keyboard` + bundle `org.novalinux.osui`) với
  static archive arm64, header, source, docs, manifest/checksums VQE format 1.
  `nova-status.h` tách riêng khỏi `nova-ui.h`; mỗi component có macro version.
- `build/make_rootfs.sh` pack → resolve (`/root/build/vqe-osui`) → cài
  `/usr/share/vqe/*.vqe` + `installed.json`; mọi app C, shell, `qeaf-run`,
  music/video Rust link từ cùng bộ archive đã resolve (nova-ui-rs gộp
  object các package vào `libvui.a` khi có `NOVA_VQE_UI_ROOT`; `qeaf-run` link
  cùng archive khi build trong rootfs). Nhờ đó status bar/keyboard/clipboard
  của app hệ thống và app cài ngoài `.qeapp` (qua runtime ABI v8 + host vẽ
  status bar) luôn đồng bộ theo một phiên bản OS.
- Đồng bộ VQEAFEngine: `libs/novalinux-osui/vqe/` giữ bản sao `.vqe` cùng hash;
  `sdk/tools/vqe.py pack` đưa vào `dist/vqe/` + bundle chính (32 gói, 30
  payload); simulator Windows sync `nova-ui.h`, `nova-status.h`, `nova-kb.c`,
  `nova-clipboard.h`, `nova-gesture.h` và stub helper pin; 16/16 test package
  qua. Chi tiết: [`os-libraries.md`](os-libraries.md).

### 15.24 Cơ chế âm lượng trung tâm 4 luồng (Audio/Volume State) (2026-12-18)

- Thêm component `tools/ui-kit/nova-volume.c/.h` (package `.vqe`
  `org.novalinux.volume`, archive `libnova-volume.a`), quản lý một trạng thái
  chung `/opt/state/volume_state` gồm 4 luồng `media`, `ring` (chuông/thông
  báo), `alarm`, `call`; mỗi mức kẹp `0..100`, có `selected`, `muted`, `dnd`,
  `mute_prev[]`/`dnd_prev_ring` và bộ đếm sự kiện `seq`. Ghi/đọc tuần tự bằng
  `/opt/state/volume.lock` + rename nguyên tử; mirror các tệp legacy
  `/opt/state/volume*`, `/opt/state/volume_muted`, `/opt/state/dnd` và import
  thay đổi legacy mới hơn (tương thích binary cũ đang chạy).
- **Routing**: `nv_vol_route_stream()` ưu tiên `call_active` → marker báo thức
  → chuông → media → mặc định `Chuông/Thông báo`; marker hoạt động là
  `/opt/state/volume_active_<stream>.<pid>` (tự dọn pid chết). HUD mở rộng và
  Control Center ghi đè luồng đang chọn (`selected`); app gọi
  `nv_volume_set_active(stream, on)`.
- **Phím cứng/headset**: `nv_poll()` bắt `KEY_VOLUMEUP/DOWN` (114/115) trong
  mọi app dùng `nova-ui`; `qeaf-run` cũng xử lý trực tiếp hai mã này cho
  `.qeapp`/game. Nhấn từng nấc ±10, giữ lặp sau 400 ms mỗi 80 ms, áp mixer khi
  nhả phím; `nv_volume_tick()` phát hiện `seq` đổi từ tiến trình khác.
- **HUD**: dùng font icon Google Material Icons (`MaterialIcons.ttf`):
  popup thu gọn là thanh trượt dọc nổi với badge tròn icon luồng (music_note/
  notifications/alarm/phone_in_talk), track + thumb, phần trăm trực tiếp, icon
  `tune` mở rộng và nút tròn `volume_off`; dialog mở rộng có header `graphic_eq`
  + tên luồng/%, 4 thanh Nhạc/Chuông/Báo thức/Gọi với badge icon Material và
  nút `volume_off` (Im lặng: tắt media+ring+call, giữ alarm, lưu/khôi phục
  `prev`) + `do_not_disturb_on` (Không làm phiền: lưu/khôi phục ring); kéo
  thanh ghi trạng thái ngay, áp mixer khi thả.
- **Control Center**: slider dùng trạng thái trung tâm cho luồng `selected`;
  thêm 4 chip chọn luồng (Nhạc/Chuông/Báo thức/Gọi, action
  `A_VOL_MEDIA..A_VOL_CALL`). Khi CC mở, phím cứng điều khiển luồng đang chọn
  (`nv_volume_set_override`); slider CC tự là indicator nên không bật HUD rời;
  khi đóng CC, phím cứng trở lại routing tự động. `shell_core.c`/`shell-vq`
  bỏ hẳn bộ đếm/tiến trình `shell_volume` riêng và async applier trùng lặp.
- **Mixer/thiết bị ra**: `/usr/bin/volume-set <stream> <level>` áp
  `SoftMaster` (PCM default dmix, loa/tai nghe có dây) + `HPHL/HPHR Volume`
  (PA 0..24) cho media/ring/alarm, `Voice Rx Gain`/`Voip Rx Gain` cho call; gọi
  không tham số vẫn restore media lúc boot/`audio-route`.
- **Ứng dụng**: `nova-ui-rs` bổ sung FFI `volume_stream_level`,
  `volume_set_stream(_ex)`, `volume_set_active`, `volume_selected_stream`...
  Music player dùng slider OS cho luồng Media (bỏ gain riêng trong player),
  Video/Music publish marker khi phát, `qeaf-run` giữ marker Media và
  vẽ HUD qua `nv_present`; mọi app gọi tick HUD để hold-repeat/auto-hide hoạt
  động. Chi tiết & API: [`audio-volume.md`](audio-volume.md).

### 15.25 Thư viện `.vqe` điều khiển riêng chuông/báo thức (`org.novalinux.alert`) (2026-12-18)

- Thêm `tools/ui-kit/nova-alert.h/.c` (package `novalinux-alert-0.1.0.vqe`,
  `org.novalinux.alert`, phụ thuộc `org.novalinux.volume`): phát tone dựng sẵn
  (`chime`, `notify`, `alarm`, `urgent`, sinh WAV 44.1 kHz 16-bit stereo vào
  `/tmp` rồi cache) hoặc file `.wav` (aplay) / `.mp3` (mpg123) qua PCM riêng
  `ring` / `alarm`; API `nv_alert_play`, `nv_alert_play_tone`, `nv_alert_stop`,
  `nv_alert_stop_all`, `nv_alert_tick`, `nv_alert_active_mask`,
  `nv_alert_is_playing`, `nv_alert_set_volume/get_volume`, `nv_alert_set_sound/get_sound`.
- `/etc/asound.conf` thêm PCM softvol `ring` (`RingMaster`) và `alarm`
  (`AlarmMaster`) trên cùng `dmixa`; `volume-set` đổi `media/ring/alarm` sang
  3 control riêng và giữ `HPHL/HPHR Volume` cố định 16; `nv_vol_apply_all()`
  áp từng luồng độc lập (call chỉ khi `call_active`), thêm
  `nv_vol_set_stream_volume()` giữ `selected` và tôn trọng mute/DND.
- `org.novalinux.ui`/app C/QEAF link thêm `libnova-alert.a`; `org.novalinux.osui`
  bundle còn 7 component; VQEAFEngine sync 8 gói, simulator thêm `nova-alert.h`,
  test lên 34 gói/32 payload/32 resolve. Chi tiết: [`audio-alert.md`](audio-alert.md).

### 15.26 Control Center: tab luồng âm lượng dùng Material Icons & sửa bố cục tính năng kéo thả đa trang (2026-12-18)

- **Tab menu âm lượng** (Nhạc/Chuông/Báo thức/Gọi) trong Control Center dùng
  cùng bộ glyph Google Material Icons với HUD thông báo âm lượng: `music`
  (music_note `E405`), `notifications` (`E7F4`), `alarm` (`E855`), `call`
  (phone_in_talk `E61D`) kèm nhãn. Portrait đặt 4 tab dưới thanh trượt âm
  lượng; landscape đặt 4 tab gọn ở header (bên phải ngày, trước gear/nút
  Xong) nên khi xoay màn hình không bị tràn hay cắt chữ; tab đang chọn tô
  accent giống HUD/CC.
- **Bố cục tính năng có thể sửa** (`screens_system.c`): 10 tính năng hiện có
  (Wi-Fi, Bluetooth, Đèn pin, Giao diện, Xoay, Khóa, Trợ lý, Gần đây, Cài đặt,
  Nguồn) chuyển thành lưới icon kiểu ứng dụng **4 cột × 3 hàng**, nhiều trang
  (tối đa 8 trang; mặc định 1 trang, 2 ô cuối trống). Mỗi tile có plate bo
  góc + icon Material + nhãn + dòng trạng thái (Đang bật/Tắt/Tối/Sáng/độ xoay°),
  tile bật (Wi-Fi, Bluetooth, Đèn pin, Giao diện) tô accent; hit-test theo ô.
- **Chỉnh sửa kiểu Home Screen**: nhấn giữ một tile để vào **Jiggle/Edit Mode**
  (rung, tile rung nhẹ, pill **Xong** ở góc phải thay gear). Trong edit mode:
  kéo tile để sắp xếp — cùng trang thì dồn/chèn ô như Home, khác trang thì
  hoán đổi vị trí; kéo tile tới mép trái/phải màn hình giữ **450 ms** để lật
  trang hoặc tạo trang mới ở mép phải; vuốt ngang trên lưới để chuyển trang
  (cả khi không edit, nếu nhiều trang); có thể kéo tile ngay trong edit mode
  không cần giữ lâu lần nữa. Chạm **Xong** hoặc vùng ngoài lưới để thoát edit;
  rời Control Center tự thoát edit và hủy drag. Trong edit mode tap vào tile
  hoặc thanh trượt không kích hoạt action.
- **Lưu bố cục bền**: `/opt/state/cc_layout` dạng `page row col key` (cùng quy
  ước Home), ghi nguyên tử `.tmp` + `fsync` + `rename`; lần khởi động sau đọc
  lại, khóa lạc/ô trùng/khóa lạ ngoài phạm vi bị bỏ qua và tính năng thiếu được
  tự xếp vào ô trống đầu tiên; thiếu/hỏng file dùng bố cục mặc định. Biến môi
  trường `NOVA_CC_LAYOUT` cho phép đổi đường dẫn khi test.
- **Input**: `org.novalinux.ui` thêm `nv_capture_long_press(int on)` — khi bật,
  `nv_poll()` phát `NV_EV_LONG` cho ngón tay giữ yên trong vùng capture
  (Control Center bật, các màn khác tắt), sau đó stream `NV_EV_DRAG` và trả
  `NV_EV_DROP` khi nhả (kể cả nhả không di chuyển); `finish_touch()` phân biệt
  long-press với tap thường. `nova-shell-vq.c` xử lý long-press tile, drag/drop,
  chặn tap khi edit, gọi `vq_cc_anim_tick()` mỗi vòng 20 ms cho jiggle và edge
  dwell; debug `state` ghi thêm `cc grid=x,y,w,h cell=cw,ch page=… pages=… edit=…`.
- **Kiểm thử**: host preview `bash tools/shell/preview.sh` + `SHELL_SCREEN=control`
  (`SHELL_CC_EDIT=1`, `NOVA_HOST_LAND=1`) render đúng portrait/landscape/edit;
  smoke test host `SHELL_CC_TEST=1` kiểm tra long-press → kéo cùng trang →
  giữ mép phải tạo trang 2 → drop và ghi file layout →
  `CC_HOST_TEST_PASS fails=0`; VQEAFEngine `test_vqe_packages.py` **17/17**
  qua; `build/make_rootfs.sh` rc=0. Máy đang có phiên ứng dụng nên shell mới
  được hot-swap atomically; kiểm tra tương tác trực tiếp trên thiết bị sẽ có
  sau khi khởi động lại shell/reboot hoặc flash ảnh mới.

### 15.27 Ghim ứng dụng vào Dock / kéo thả icon xuống Dock (2026-12-18)

- **Mô hình Dock:** 4 khe cố định (`dock_idx[4]`, `HOME_DOCK_SLOTS`), mỗi app
  thuộc Dock được lưu theo `dock_index` thay vì `(page,row,col)`. App đang ở
  Dock không còn nằm trùng trên lưới Home (`home_items_build()` bỏ qua app có
  `home_dock_slot_of(i) >= 0`); kéo ra khỏi Dock app trở lại lưới theo ô thả.
- **Kéo từ lưới vào Dock:** nhấn giữ icon trên lưới rồi kéo xuống vùng Dock
  (từ `dock_top - 8 dp` tới đáy); lớp nổi của icon vẫn theo ngón tay. Khe đích
  tính theo vị trí ngang (4 khe đều nhau):
  - **Dock còn khe trống:** khe trống gần nhất được dịch về vị trí thả, các
    icon nằm giữa dịch 1 khe để chừa chỗ; placeholder accent hiện ở khe đích.
    Thả tay → app vào Dock, xoá khỏi lưới, lưu `/opt/state/home_dock` và cập
    nhật `home_layout`.
  - **Dock đầy 4/4:** thay thế/hoán đổi tại khe đích; icon bị thay được đưa
    về đúng ô lưới cũ của app kéo (nếu icon đó đang nằm trong thư mục thì rút
    khỏi thư mục trước), nên Dock luôn ≤ 4 icon và không mất icon nào.
  - Thả ra ngoài vùng hợp lệ → khôi phục nguyên trạng bố cục cũ.
- **Kéo trong Dock:** kéo icon Dock sang khe khác để sắp xếp lại (dồn khe,
  placeholder hiện tại khe đích); thả về đúng khe cũ giữ nguyên. Thứ tự Dock
  giữ nguyên khi vuốt sang trang 2, 3… vì Dock vẽ độc lập với `home_page`.
- **Kéo từ Dock ra lưới:** kéo icon Dock tới ô lưới hợp lệ — nếu ô trống, app
  vào lưới và khe Dock trống; nếu ô đã có app, hoán đổi (app lưới vào khe Dock,
  app Dock vào ô lưới); ô thư mục hoặc ngoài lưới thì huỷ và icon về Dock.
  Trong lúc kéo ra khỏi Dock, khe gốc hiện placeholder viền accent.
- **Lưu bền:** `/opt/state/home_dock` gồm 4 dòng id app (dòng trống = khe
  trống), ghi atomic `.tmp` + `fsync` + `rename` qua `shell_dock_save()`;
  `shell_scan_apps()` đọc lại theo id sau khi sắp xếp app, thiếu/rỗng file thì
  dùng mặc định browser/camera/files/settings. Thay đổi khe được ghi cùng lúc
  với `home_layout` qua `home_layout_update_for_dock()` (xoá key app vào Dock,
  thêm key app bị hoán đổi về ô cũ), không làm xáo trộn các app khác.
- **Kiểm thử:** host smoke `SHELL_DOCK_TEST=1` kiểm tra: kéo app lưới vào Dock
  đầy (swap + icon cũ về đúng ô lưới + file `home_dock`), đổi thứ tự Dock đầy,
  kéo icon Dock vào ô lưới (swap), kéo ra ô trống (nếu có), thả vào Dock có
  khe trống (reflow giữ đủ 3 icon cũ), và `shell_scan_apps()` load lại theo id
  → **`HOME_DOCK_TEST_PASS fails=0`**. `bash tools/shell/preview.sh` render
  Home với Dock loại khỏi lưới không lỗi; VQEAFEngine **18/18** test.

### 15.28 Thư viện cuộn màn hình dùng chung (`org.novalinux.scrolling`) (2026-12-18)

- **Thư viện:** `tools/ui-kit/nova-scroll.h` + `nova-scroll.c`, đóng gói
  `novalinux-scrolling-0.1.0.vqe` (`lib/libnova-scroll.a`) trong bundle
  `org.novalinux.osui`; C thuần, không phụ thuộc DRM/UI/`libm`. Tài liệu chi
  tiết + bảng lỗi: `docs/scrolling.md`.
- **Input & Gesture:** touch slop + khóa trục (`AUTO`/`VERTICAL`/`HORIZONTAL`,
  trục sai bị `REJECTED`); cộng dồn delta tương đối từng sự kiện, clamp
  `[min_offset,max_offset]`; `touch_down()` hủy fling/bounce tức thì, giữ
  nguyên offset (không snapback); guard mép hệ thống + `nv_scroll_claim()`
  (viewport/guard) và nested scroll `nv_scroll_set_parent()` chuyển phần dư
  con → cha; `nv_scroll_anchor_save()` + `nv_scroll_reflow()` giữ item mốc khi
  nội dung đổi kích thước hoặc xoay màn hình.
- **Vật lý:** mẫu vận tốc 8 điểm gần nhất (cửa sổ ≤120 ms, bỏ qua nếu dừng
  >80 ms), fling giảm tốc hàm mũ tích phân chính xác
  `dx = v0*tau*(1-exp(-dt/tau))` với phần lẻ Q8 (60 Hz và 120 Hz lệch <2 px);
  chạm biên clamp cứng (`bounce=0`) hoặc lò xo overscroll tới hạn
  (`bounce=1`, cao su + giới hạn `max_overscroll`); `tick(dt_ms)` clamp
  `max_frame_dt_ms` khi khung treo; `nv_scroll_work_allowed()` báo lúc nào
  được phép làm việc nặng ngoài UI thread.
- **Nhịp khung hình & hiển thị:** `nv_scroll_pacer_*` theo `refresh_hz`
  (60 Hz ≈16,6 ms / 120 Hz ≈8,3 ms, cadence cố định bắt kịp khung lỡ);
  `nv_scroll_visible_range_uniform/var()` + `nv_scroll_recycled_slot()` cho
  culling viewport và tái sử dụng view.
- **Tích hợp shell:** `org.novalinux.ui` thêm `NV_EV_DOWN` +
  `nv_capture_down_event(on)` phát ngay tại `SYN_REPORT` đầu tiên trong vùng
  capture (mặc định tắt); `nova-shell-vq.c` dùng `nv_scroll_t` cho list
  Apps/Settings (`touch_slop = SDP(8)`, `bounce=0` vì VQE `scroll_y` clamp,
  60 Hz): DOWN hủy fling ngay + chặn tap oan, DRAG cập nhật delta, DROP nhả và
  tick fling; đổi màn hình reset state; fallback swipe vẫn qua
  `nv_scroll_scroll_by()`.
- **Đóng gói / build:** thêm package vào `vqe_os.py` (9 component + bundle),
  link `libnova-scroll.a` trong `make_rootfs.sh`, `tools/qeaf/build.sh`,
  `tools/media-rs/crates/nova-ui-rs/build.rs`; mirror VQEAFEngine +
  `nova-scroll.h` simulator được sync; `test_vqe_packages.py` **19/19** OK
  (39 gói dist, bundle chính 37 payload).
- **Kiểm thử:** host unit test `SCROLL_TEST_PASS` (slop/khóa trục/clamp,
  touch-down giữa fling, guard/nested, fling 60 vs 120 Hz, clamp dt,
  overscroll/bounce, reflow/xoay, culling/recycle, pacer, work_allowed);
  `aarch64-linux-gnu-gcc-12 -static` build test thành công; host preview shell
  `bash tools/shell/preview.sh` rc=0. Xem mục build trong
  `CHANGELOG/2026-12-18.md` để biết hash ảnh chưa flash.

### 15.29 Widget Hình nền & đồng bộ ứng dụng Wallpaper (2026-12-18)

- **Widget Hình nền:** thêm mục *Hình nền* vào màn *Tiện ích* (bật/tắt
  `/opt/state/home_w_wallpaper`, mặc định tắt); thẻ ở đầu trang chính hiển thị
  preview cover-crop của hình nền home đang dùng (cập nhật cả khung hình nền
  động), nhãn loại (`Ảnh tĩnh`/`Ảnh động`/`Video động`/`Video tĩnh`/`Mặc định`)
  và tên tệp nguồn đọc từ `/opt/state/wallpaper_home.info`; chạm mở
  `/usr/bin/nova-wallpaper` (`A_WALLPAPER_EDIT`).
- **Đồng bộ Wallpaper:** menu nhấn giữ trang chính *Sửa hình nền* chuyển sang mở
  ứng dụng Wallpaper (bỏ `vq_wall_cycle()` cũ không cập nhật metadata/xóa gói
  động). `vq_wallpaper_poll()` kiểm tra inode/mtime/size các tệp hình nền
  home/lock tối đa mỗi 500 ms khi ở Home/Lock, gọi `shell_wallpaper_reload()`
  + `home_bg_invalidate()`; kết hợp reload khi app trả quyền về shell và cache
  preview theo generation/nguồn nên widget và app luôn đồng bộ.
- **Kiểm thử:** host smoke `SHELL_SCREEN=home SHELL_WALL_TEST=1` →
  `WALLPAPER_WIDGET_TEST_PASS fails=0`; preview `out/vqg-demo/shell-home-wallpaper.png`
  (widget + preview ảnh, nhãn `Ảnh tĩnh`, tên tệp) và
  `out/vqg-demo/shell-widgets.png` (mục *Hình nền* trong *Tiện ích*) đúng;
  `preview.sh` rc=0.

### 15.30 Home Indicator & safe area dùng chung (`org.novalinux.home-indicator`) (2026-12-18)

- **Thư viện:** `tools/ui-kit/nova-home-indicator.h/.c`, package
  `novalinux-home-indicator-0.1.0.vqe` (`lib/libnova-home-indicator.a`) trong
  bundle `org.novalinux.osui`; tài liệu `docs/home-indicator.md`.
- **Hình ảnh:** pill 134×5 dp bo tròn, cách đáy 8 dp, vẽ trong `nv_present()`
  của `nova-ui` (trước volume HUD) nên mọi app dùng nova-ui và cả frame VQE
  shell đều có mặc định; tự chọn màu sáng/tối theo độ sáng nền phía trên.
  Bỏ bản vẽ trùng ở Browser C và pill thủ công trong Control Center.
- **Safe area:** `nv_hi_default_safe_bottom()` = 24 dp (72 px @1080×2340),
  `nv_hi_default_content_bottom()` = H − inset; Files nâng bottom nav lên trên
  safe area, Camera chừa 24 dp, Wallpaper/Browser chừa gesture strip, QEAF
  runtime thu letterbox canvas lên trên dải an toàn; Rust browser cộng
  `safe_bottom()` vào chiều cao toolbar đáy.
- **Input arbitration:** dải đáy 57 dp (touch slop 10 dp, commit 87 dp, hold
  350 ms, vuốt ngang 36 dp) do `org.novalinux.home-indicator` xử lý qua
  `NovaGesture`; vuốt lên nhanh → Home, giữ → Recents, vuốt ngang thanh →
  `PREV_APP`/`NEXT_APP`; khi đã claim thì list bên trong không nhận scroll.
- **Chuyển app nhanh:** các app (Files, Music, Camera, Wallpaper, Browser C,
  Rust Browser/Music/Video, QEAF runtime) ghi `after_app` `prev`/`next` rồi
  suspend; `shell_core.c` resume app kế cận trong `recent_ids`
  (`shell_launch_no_anim`); trong Recent Apps vuốt ngang thanh đổi trang thẻ.
- **Kiểm thử:** `HOME_INDICATOR_TEST_PASS`, `test_gesture` ALL TESTS PASSED
  (thêm 2 ca vuốt ngang trái/phải thanh đáy), `preview.sh` rc=0 (Home/Recents/
  Control có pill), `tools/files/preview.sh` rc=0; VQEAFEngine **20/20**.

### 15.31 Đèn pin / đèn flash dùng chung (`org.novalinux.flashlight`) (2026-12-18)

- **Thư viện:** `tools/ui-kit/nova-flashlight.h/.c`, package
  `novalinux-flashlight-0.1.0.vqe` (`lib/libnova-flashlight.a`) trong bundle
  `org.novalinux.osui`; tài liệu `docs/flashlight.md`.
- **Port driver:** `drv-power/src/flashlight.rs` (PM6150L qpnp-flash-led-v2,
  SPMI slave 5/0xd300) được chuyển sang LED class của kernel
  `leds-qpnp-flash-v2`: offset kênh Flash0/1/2/Torch 0x40/0x50/0x60/0x70,
  brightness 0..255 → 3-bit level (`(b*7+254)/255`), trần dòng
  `min(max, thermal_ma)` tính `(max*level+3)/7`, nhiệt độ `pm6150l-tz`
  derate `[1000,500,200]` mA tại `<=59/60..79/>=80 °C`, fault
  OPEN/SHORT/DROOP, torch/flash loại trừ nhau, fallback `white`.
- **Sửa lỗi đèn không sáng:** kernel chỉ stage dòng khi ghi
  `led:torch_0/1/brightness`; thư viện bật thêm `led:switch_0/1=1` khi áp
  brightness và tắt switch trước khi tắt. Trên máy thật, bật switch làm điện
  áp pin tụt ~34 mV (LED tiêu thụ dòng), tắt thì hồi lại.
- **Tích hợp shell:** `shell_torch()` gọi `nv_flash_torch_on/off()` và lưu
  `/opt/state/torch`; `shell_init_state()` đồng bộ `torch_on()` với switch
  thực; vòng lặp shell gọi `shell_torch_poll()` (throttle 2 s) để áp derate
  nhiệt và đồng bộ khi tác nhân ngoài đổi switch. Control Center tile
  "Đèn pin" và chip màn hình khóa dùng chung `torch_on()`/`shell_torch()`.
- **`nova-hw torch`:** `tools/hw/nova-hw.c` gọi thẳng thư viện (mA CLI quy đổi
  sang brightness), nên CLI và UI cùng đường điều khiển; `make_rootfs.sh`
  link `nova-hw` với `libnova-flashlight.a`.
- **Đóng gói / test:** `vqe_os.py pack` 12 gói (11 component + bundle),
  `vqe.py verify` OK, resolve 11 package; `test_vqe_packages.py` **22/22** OK
  (44 gói dist, bundle chính 42 payload); `test_flashlight.c` →
  `FLASHLIGHT_TEST_PASS` (host + static aarch64 trên máy thật); host preview
  shell rc=0; QEAF `tools/qeaf/build.sh` rc=0.

### 15.32 Icon Wallpaper mới và gỡ ứng dụng YouTube (2026-12-19)

- **Icon Wallpaper:** vẽ bằng VPEPixel (`tools/make_nova_app_icons.py` →
  `icon_wallpaper()`): tile squircle lavender pastel, khung ảnh trắng glossy,
  trời xanh, mặt trời vàng và hai dãy núi mint/indigo. Sinh
  `wallpaper_128.vpe` + `wallpaper.png`; `tools/launcher/gen_color_icons.py`
  xuất `tools/launcher/icons/nova_app_icons.h` (23 tile, thêm `ac_wallpaper`).
  Shell dùng `builtin_tile_icon()` nên tile hiện ở Home/Apps/Dock/Recents mà
  không cần sửa code vẽ; glyph `wallpaper` giữ làm fallback.
- **Gỡ YouTube:** xoá `rootfs-overlay/usr/bin/nova-youtube`; bỏ tile `youtube`
  khỏi `BUILTINS[]`, mapping launch và `job_aware()` trong `shell_core.c`,
  tint trong `screens_chrome.c`, mapping trong `shell_icons.c`, danh sách app
  AI (`ai_tools.c`) và `chmod` trong `make_rootfs.sh`; xoá `docs/youtube.md`,
  mục 4.1 trong `docs/browser.md` và cập nhật README. Trình duyệt vẫn mở
  youtube.com như một trang web bình thường (quick access giữ nguyên).
- **Kiểm thử:** `tools/shell/preview.sh` rc=0; ảnh `wallpaper.png` và preview
  Home/Apps hiển thị tile Wallpaper mới; `gen_color_icons.py` báo 23 icons;
  grep không còn tham chiếu app YouTube trong shell/rootfs/docs.

### 15.8 Bàn phím PIN & ứng dụng Điện thoại theo mẫu Material light (2026-12-19)

- **`tools/shell-vq/keypad_ui.c`:** bộ dựng dùng chung cho màn PIN và Phone:
  nền trắng ấm gradient nhẹ (`vq_light_bg`/`vq_light_sheet`), pill trắng bo
  tròn có viền mảnh + shadow, số lớn đen + chữ nhỏ xám (1 voicemail, 2 ABC …
  9 WXYZ, `* ,`, `0 +`, `# ;`), pill gọi xanh lá, pill icon bàn phím chấm,
  pill backspace.
- **Màn nhập mật khẩu:** `vq_build_lock` khi có PIN/Face ID vẽ nền sáng, đồng
  hồ/ngày màu tối, tiêu đề + 4 chấm PIN (chấm đen khi đã nhập, viền xám khi
  trống, đỏ khi sai) và bàn phím mới; Face ID lock dùng layout sáng (tile
  face xanh, thanh tiến trình xanh, chữ tối). OOBE bước PIN, màn tạo/đổi/verify
  PIN trong Settings → Face ID & Mật mã và app-gate fallback cũng dùng chung
  keypad/nền sáng; hit-test `vq_pinpad_hit` giữ nguyên mã trả về (0–9, -1
  backspace góc dưới phải, -2 ô trống dưới trái).
- **Ứng dụng Điện thoại hệ thống (`S_PHONE`, `screens_phone.c`):** mở từ tile
  Phone qua `vq_phone_open()` (weak hook trong `shell_core.c`), layout theo ảnh
  mẫu: thanh kéo trên, vùng hiển thị số, lưới 3×4 pill số + chữ, hàng hành
  động (dialpad dots / pill gọi xanh / backspace), pill điều hướng Calls ↔
  Contacts; nhập số/`*`/`#`, xoá, chuyển tab Contacts (placeholder “Chưa có
  liên hệ nào”); bấm gọi hiện toast “Chưa hỗ trợ gọi điện” (chưa có QMI
  telephony). Vuốt Home/Back trở về Home như màn shell khác.
- **Preview/test host:** `bash tools/shell/preview.sh` rc=0 sinh
  `shell-phone.png`, `shell-phone-dial.png`, `shell-lock-pin.png`,
  `shell-faceid-pin.png`, `shell-faceid-gate-pin.png`, `shell-oobe-pin.png`;
  `SHELL_PHONE_TEST=1` → `PHONE_HOST_TEST_PASS fails=0` (thử nhập 1-5-0, xoá,
  đổi tab Calls/Contacts, bấm gọi); `SHELL_FACEID_TEST=1` →
  `FACEID_HOST_TEST_PASS fails=0`.

### 15.9 Thông báo kết nối di động khi khởi động (2026-12-19)

- Khi vào launcher/Home sau khởi động, shell hiện **thẻ thông báo “Kết nối
  di động”** ở đầu màn hình (dưới status bar) với 3 dòng trạng thái thật:
  - **Di động / SIM:** đọc `/dev/subsys_modem` + `/tmp/qrtr-ns.log`
    (`server svc=11` = UIM): `Modem + UIM OK · chưa có QMI` /
    `Modem PIL OK · chưa có QMI` (chấm vàng), hoặc `Chưa nạp modem` (đỏ).
  - **Wi-Fi:** `/sys/class/net/wlan0/operstate` + `wpa_cli status`:
    `Đang khởi động (WLFW/BDF)` → `Đang kết nối...` → `Đã kết nối: <SSID>`
    (chấm xanh) / `Không có thiết bị Wi-Fi` (đỏ).
  - **Bluetooth:** `/sys/class/bluetooth/hci0` + `address` + `shell_bt_on()`:
    `hci0 chưa bind bộ điều khiển` (vàng) / `Đã bật · <MAC>` (xanh) /
    `Đang tắt` (xám) / `Không có bộ điều khiển` (đỏ).
- Thẻ cập nhật trực tiếp mỗi ~1 s khi đang ở Home (`vq_conn_notif_poll()`
  trong vòng lặp shell); nút `×` góc phải đóng thông báo cho phiên shell hiện
  tại (hiện lại sau khi khởi động lại). Các vùng chạm trên thẻ được swallow
  để không vô tình mở icon Home phía sau.
- Preview host: `out/vqg-demo/shell-home.png`; kiểm tra trên thiết bị:
  ảnh chụp màn hình Home sau boot hiển thị thẻ với trạng thái thật, Wi-Fi
  chuyển sang kết nối sau khi WLFW/DHCP xong.

### 15.33 Tùy chỉnh phông chữ, cỡ chữ, độ đậm & chữ nghiêng (2026-12-19)

- Quy tắc font, bảng file trạng thái và cách áp dụng cho từng tầng: xem
  [fonts.md](fonts.md) (cập nhật 2026-12-20); mục này ghi chi tiết triển khai
  shell/nova-ui.
- **Vị trí:** Cài đặt → Hiển thị → **Tùy chỉnh hiển thị** (`A_DISPLAY_CUSTOM`
  → `vq_settings_sub = 17`, `vq_build_display_custom()` trong
  `screens_system.c`). Trang gồm card **Thu phóng màn hình**, card xem trước
  “Aa” + chuỗi mẫu vẽ bằng chính lựa chọn hiện tại, và các dòng: **Phông chữ**
  (Roboto → Montserrat → Ubuntu → DejaVu Mono), **Cỡ chữ** (5 mức 85–150%,
  chung với Trợ năng), **Độ đậm** (Chuẩn/Đậm vừa/Đậm), **Chữ nghiêng**
  (switch) và **Đặt lại mặc định**.
- **Thu phóng màn hình:** 3 mức **Mặc định 100%** / **Chữ lớn 110%** /
  **Lớn 120%**, lưu ở `/opt/state/display_scale` (kẹp 85–130). `SDP()` nhân
  thêm mức này nên toàn bộ bố cục và điều khiển của shell (Home, Settings,
  Control Center, màn khoá, OOBE, Phone, hộp thoại…) to lên cùng một tỉ lệ;
  mức mặc định hiển thị nhiều nội dung hơn, mức lớn cho chữ và nút lớn hơn.
  Đây là zoom giao diện shell, độc lập với cỡ chữ nên có thể cộng dồn.
- **Trạng thái:** `/opt/state/font_family` (0–3), `/opt/state/font_weight`
  (0–2), `/opt/state/font_italic` (0/1) cạnh `/opt/state/font_scale` cũ.
  App nova-ui đọc cùng file; giá trị cache trong tiến trình nên app đang mở
  nhận sau khi mở lại (shell áp dụng ngay sau `shell_rebuild()`).
- **Renderer:** `vqe_font_open_style(path, px, weight, italic)` trong
  `tools/vqgraphies/engine/vqe_font.c` và đường TTF của `nova-ui.c`.
  Độ đậm là mực cộng thêm 1–2 px ngang mỗi glyph; nghiêng là shear ~22%
  chiều cao; advance được nới tương ứng nên chữ không chồng nhau và
  `nv_textw()`/`vqe_font_width()` khớp với phần vẽ.
- **Phông đóng gói:** `Roboto.ttf`, `Montserrat-Medium.ttf` (bản thật, có
  glyph tiếng Việt), `Ubuntu.ttf`, `DejaVuSansMono.ttf` trong
  `/usr/share/fonts` (make_rootfs.sh); host preview gom vào
  `/tmp/shell-fonts` và truyền qua `NOVA_FONT_DIR`.
- **Preview host:** `SHELL_SCREEN=font` → `out/vqg-demo/shell-font.png`;
  biến thể `NOVA_FONT_FAMILY`, `NOVA_FONT_WEIGHT`, `NOVA_FONT_ITALIC` (chỉ
  trong host shim) hoặc ghi trực tiếp các file `/opt/state/font_*`.
- **Giới hạn:** chỉ áp dụng cho đường TTF (fallback bitmap 8×16 giữ nguyên),
  icon font Material không đổi kiểu, chưa hỗ trợ tải font do người dùng chọn.

### 15.34 True Tone theo ánh sáng môi trường (2026-12-19)

- **Vị trí:** Cài đặt → Hiển thị → hàng **True Tone** (switch) ngay dưới Độ
  sáng; phụ đề “Tự chỉnh màu theo ánh sáng môi trường”, giá trị hiển thị lux
  hiện tại hoặc “Không có cảm biến”.
- **Trạng thái:** `/opt/state/true_tone` (0/1). Khi bật, shell ấm hoá khung
  hình theo lux: `<10` → warmth 60, `<50` → 48, `<200` → 36, `<1000` → 22,
  `<5000` → 10, còn lại trung tính. LUT kênh áp trong `present()` lúc copy
  sang panel: đỏ giữ nguyên, xanh lá giảm nhẹ, xanh dương giảm nhiều nhất;
  không đổi độ sáng. Mức warmth 0 thì bỏ qua vòng lặp điểm ảnh.
- **Nguồn lux:** `/opt/state/ambient_lux` (daemon cảm biến hoặc host preview
  ghi) trước, sau đó các kênh IIO `in_illuminance_input`. Không có nguồn thì
  `nv_ambient_lux()` trả -1, UI báo không có cảm biến và không cho bật.
- **Đồng bộ:** vòng lặp shell chia lux thành 6 bucket, đổi bucket khi True
  Tone đang bật thì `shell_dirty=1` để vẽ lại (khoảng 1 giây/lần).
- **Giới hạn phần cứng:** hiện chưa có driver ALS hay daemon SSC nào bind
  trên máy (xem `DRIVER_STATUS.md`, `HARDWARE_COMPATIBILITY.md`), nên trên
  thiết bị thật tính năng sẽ báo “Không có cảm biến” cho tới khi sensor
  service chạy và ghi lux. Phần hiển thị/áp màu đã sẵn sàng.
- **Preview host:** `SHELL_SCREEN=settings|home`, `NOVA_TRUE_TONE=1`,
  `NOVA_AMBIENT_LUX=<lux>`; ảnh so sánh cho thấy kênh xanh dương giảm từ
  trung bình 52,4 (tắt) xuống 39,8 ở 5 lux trong khi đỏ không đổi.

### 15.35 Ngày & giờ: date picker, time picker & menu `.vqe` (2026-12-21)

- **Vị trí:** Cài đặt → Ngày & giờ (`vq_settings_sub = 11`,
  `vq_build_datetime_settings()` trong `tools/shell-vq/screens_system.c`).
- **Ngày:** hàng **Ngày** mở dialog lịch từ
  `vqeafengine-date-picker-0.1.0.vqe` (`qeaf_date_picker.h`): lưới 6×7, chọn
  ngày, chuyển tháng `‹ ›`, dropdown tháng, hôm nay/đang chọn, Cancel/OK.
  OK ghi ngày vào đồng hồ hệ thống (giữ giờ/phút hiện tại), đặt
  `/opt/state/time_auto=0` và lưu `/opt/state/time`.
- **Giờ & phút:** gộp hai hàng cũ thành một hàng **Giờ & phút** mở dialog từ
  `vqeafengine-time-picker-0.1.0.vqe` (`qeaf_time_picker.h`): mặt đồng hồ 12
  số, ô giờ/phút, AM/PM, icon đổi bàn phím (bánh xe) — chạm cột bánh xe để
  tăng/giảm. OK đặt giờ/phút hiện tại (giữ ngày), tắt tự động và lưu
  `/opt/state/time`.
- **Múi giờ:** hàng **Múi giờ** mở popup từ
  `vqeafengine-menu-0.1.0.vqe` (`qeaf_menu.h`): select field + danh sách
  highlight/check, trang 1 gồm 7 múi giờ đầu + mục **Múi giờ khác...**
  (submenu) vì thư viện giới hạn 8 item; trang 2 gồm 5 múi giờ còn lại +
  **Quay lại**. Chọn xong ghi `/opt/state/tz`, cập nhật `TZ` và toast.
- **Renderer/input:** `tools/shell-vq/datetime_vq.c` cung cấp bảng
  `qeaf_app_api_v6` (`fill_rounded_rect` + `blit_pixels`) vẽ vào canvas RGBA
  672×960, node ảnh VQE co theo kích thước màn hình; tap ánh xạ ngược về
  672×960. Tap ngoài dialog hoặc back gesture đóng dialog (menu trang 2 quay
  lại trang 1). Theme lấy từ palette shell sáng/tối.
- **Chạm mở picker kể cả khi Tự động đang bật:** OK sẽ tự chuyển sang thủ
  công (`time_auto=0`) để giá trị vừa chọn có hiệu lực.
- **Host preview:** `SHELL_SCREEN=datetime|datetime-date|datetime-time|
  datetime-time-wheel|datetime-tz|datetime-tz-more`; ảnh mẫu
  `out/dt-preview/dt-datetime*.png`. Test tương tác:
  `SHELL_DT_TEST=1 /tmp/shell-host/nova-shell` →
  `DATETIME_PICKER_TEST_PASS fails=0` (điều hướng tháng/dropdown/chọn ngày,
  dial giờ/phút/đổi bàn phím/bánh xe, submenu múi giờ, Cancel/outside).
- **Giới hạn:** chưa hỗ trợ kéo liên tục trên bánh xe giờ/phút (chạm hàng
  trên/dưới để ±1); nút bút chì trong date picker không có bàn phím nhập tay
  (thư viện chỉ trả action EDIT); ABI không đổi.


### 15.36 Gỡ ứng dụng / Xóa khỏi Màn hình chính kiểu iOS (2026-12-21)

- **Vị trí:** menu ngữ cảnh khi nhấn giữ biểu tượng ở Home/Thư viện ứng dụng
  (mục **Gỡ cài đặt**) và nút **Gỡ cài đặt** trong Thông tin ứng dụng.
- **Hộp thoại:** action sheet tự vẽ trong `screens_chrome.c` (không dùng
  `qeaf_dialog`): scrim đen mờ 150, thẻ tối bo tròn giữa màn hình, tiêu đề
  in đậm `Xóa "<tên ứng dụng>"?`, mô tả *“Xóa khỏi Màn hình chính sẽ giữ
  ứng dụng trong Thư viện ứng dụng của bạn.”*, ba nút pill xếp dọc:
  **Xóa khỏi Màn hình chính** (chữ trắng), **Xóa ứng dụng** (chữ đỏ),
  **Hủy** (chữ trắng). Chạm nền tối/Hủy/Back để đóng; `vq_dlg_active()` chặn
  mọi sự kiện chạm/kéo phía sau khi sheet mở.
- **Xóa khỏi Màn hình chính:** ghi id app vào `/opt/state/home_hidden`;
  `home_items_build()` và Dock/bộ nhớ đệm nền Home bỏ qua các id này. Ứng
  dụng vẫn ở `/opt/apps` và vẫn hiện trong Thư viện ứng dụng (`S_APPS`).
  Thao tác ẩn tự gỡ app khỏi thư mục (`vq_folder_remove_id`), Dock,
  `/opt/state/home_layout`; menu ngữ cảnh của app đang ẩn có **Thêm vào Màn
  hình chính** (`vq_home_unhide_app`).
- **Xóa ứng dụng:** `remove_tree()` xóa đệ quy nội bộ
  (`opendir/readdir/lstat/unlink/rmdir`) — không gọi `rm`/BusyBox, vì ảnh
  native không có các lệnh này. Sau khi xóa, `vq_home_forget_app()` dọn thư
  mục/Dock/layout/hidden, `recent_remove()`, `shell_job_close()`, xóa badge
  `/opt/state/notif/<id>`, `shell_scan_apps()` và đưa Thông tin ứng dụng/thư
  mục rỗng về Home. Ứng dụng built-in (`@builtin`) và app có
  `/opt/state/preload/<id>` (VQEAF Store…) vẫn bị chặn gỡ.
- **Kiểm thử:** host `SHELL_REMOVE_TEST=1` → `REMOVE_HOST_TEST_PASS fails=0`;
  preview `SHELL_SCREEN=home SHELL_DLG=HiFami` →
  `out/remove-preview/action-sheet.png`. Ảnh boot native chứa shell mới đã
  được flash recovery VERIFIED; trên máy thật đã thấy action sheet hiển thị,
  chạm Hủy giữ nguyên Night Racer, và gỡ thành công qua UI các app test
  `org.test.hifami` (cây thư mục lồng nhau) + `org.vqeaf.furry-guardian`
  (mất `/opt/apps/<id>` + dòng `home_layout`, App Library cập nhật còn 26 app).


### 15.37 Menu nhấn giữ icon ứng dụng kiểu action sheet (2026-12-21)

- **Vị trí:** nhấn giữ icon ở Home hoặc Thư viện ứng dụng
  (`vq_ctx_open_at` → `app_menu_draw`).
- **Giao diện:** thay `qeaf_context_menu` bằng action sheet giống menu xóa:
  scrim đen mờ 150, thẻ tối bo tròn căn giữa, đầu thẻ là icon ứng dụng + tên
  app in đậm, dưới là các nút pill xếp dọc. Menu gồm: **Thêm vào Màn hình
  chính** (nếu app đang ẩn), **Xóa ứng dụng** (chữ đỏ, chỉ app người dùng
  không phải built-in/preload), **Thông tin**, **Sắp xếp màn hình**, **Hủy**.
- **Đổi tên:** “Gỡ cài đặt” → **Xóa ứng dụng** trong menu nhấn giữ và hàng
  thao tác của Thông tin ứng dụng (`screens_system.c`); toast chặn app hệ
  thống dùng “Không thể xóa ứng dụng hệ thống”.
- **Điều hướng:** `vq_app_menu_active()` chặn tap/long/drag phía sau khi menu
  mở; chạm nền tối, **Hủy** hoặc Back gọi `vq_app_menu_close()`. Nút **Xóa
  ứng dụng** gọi `ctx_uninstall()` → mở hộp thoại xác nhận 3 nút
  (`vq_dlg = 1`); **Thông tin** mở `S_APPINFO`; **Sắp xếp màn hình** vào chế
  độ jiggle; **Thêm vào Màn hình chính** gọi `vq_home_unhide_app()`.
- **Preview/test:** `SHELL_SCREEN=home SHELL_APP_MENU=HiFami` →
  `out/remove-preview/app-menu.png`; host `SHELL_REMOVE_TEST=1` vẫn PASS.
  Ảnh boot `2b0ab4d0…` (shell `9b44078f…`, giữ Mesa softpipe) đã flash
  recovery VERIFIED và boot trên máy.


### 15.38 Volume HUD của OS trên Firefox (2026-12-21)

- **Một renderer duy nhất:** `tools/ui-kit/nova-volume-hud.h` chứa hình học
  và phần vẽ HUD volume OS (`nvh_*`), được `nova-ui.c` (DRM, mọi app/shell)
  và `nova_ui_x11.c` (cầu X11 của `firefox-ui`) cùng include. HUD đọc chung
  `/opt/state/volume_state` (stream chọn, mức, mute, DND).
- **Firefox X11:** bỏ HUD tự vẽ kiểu cũ trong `lib.rs`; `firefox-ui` gọi
  `nvx_volume_hud_draw(0)` và blit vào cửa sổ `nova-volume-hud` có bounds
  đúng hình học OS (192×912 tại 858,714 trên 1080×2340). `ffx_shape_hud()`
  dùng XShape mask 1-bit (cùng công thức bo góc `nv_rrect`) để cửa sổ chỉ
  hiện đúng silhouette pill + nút mute, phần còn lại trong suốt; Expose vẽ
  lại khi đang hiện, tự ẩn sau 1.6 s, `raise_browser_windows()` giữ HUD trên
  cửa sổ Gecko.
- **Kiểm thử:** `out/remove-preview/os-hud.png` (renderer dùng chung) và
  `out/remove-preview/os-hud-test.png` (Xvfb + `firefox-ui` mới + sự kiện
  `NOVA_VOLUME_KEY`): window shape `192x910+0+1`, HUD OS 70% + mute hiện
  trên Home Firefox và tự unmap sau 1.7 s. `firefox-ui` trên máy sha
  `b348f5a0…`; không cần flash boot.


### 15.39 Khôi phục hướng xoay gốc khi thoát game ngang (2026-12-22)

- **Hành vi:** màn hình hệ thống đang dọc (rotation 0°/180°) → mở game có
  `manifest.json` `"orientation":"landscape"` (DOOM, Night Racer…) → thoát
  game (Back/menu thoát/crash/SIGKILL) hoặc vuốt Home/Recent Apps → Home/
  Recents luôn trở lại đúng hướng xoay trước khi mở game, không còn kẹt
  ngang 90°.
- **QEAF runtime (`tools/qeaf/src/qeaf-run.c`):**
  - Khi handoff hệ thống (Home/Recents/Control Center/đổi app), gọi
    `nv_set_rotation(previous_rotation)` sau `nv_ui_release()` và trước
    `raise(SIGSTOP)`; lúc resume áp lại `nv_set_rotation(90)` cho app
    landscape rồi mở lại input/present.
  - Thêm `qeaf_exit_cleanup()` đăng ký bằng `atexit()` ngay sau `nv_ui_init()`
    (cờ `g_cleanup_armed/display_up/rotated/prev_rot`): nếu module gọi
    `exit()` giữa chừng, dọn marker media, `nv_ui_release()` và trả rotation
    cũ. Handoff tạm xóa cờ display/rotated để SIGSTOP không đụng display;
    resume đặt lại cờ. `close_display()` và đường kết thúc bình thường dùng
    chung cleanup, không double-free.
- **Shell fallback (`tools/shell/shell_core.c`, `shell_launch`):**
  - Lưu `rot_before = nv_rotation()` trước khi nhả display/spawn app.
  - Sau `wait_foreground(p)` (dù app suspend, tự thoát, crash hay bị
    SIGKILL), nếu `/opt/state/rotation` khác `rot_before` thì gọi
    `nv_set_rotation(rot_before)` trước `nv_ui_init()`. Đây là lưới an toàn
    cuối cùng để Home/Recents không bao giờ kế thừa rotation landscape của
    app đã chết.
- **Kiểm thử trên máy thật (sau flash boot `a97bf975…`, shell `bc53570f…`,
  qeaf-run `ccf6e933…`):**
  - DOOM mở → `rotation=90`; vuốt nhanh đáy→lên → log
    `qeaf-run: home handoff`, app state `T` (SIGSTOP), rotation về 0°,
    shell Home `screen=1 rot=0`; chạm lại DOOM → chạy tiếp, rotation 90°.
  - Vuốt đáy→lên giữ 350 ms → log `qeaf-run: recents handoff`, app state `T`,
    rotation 0°, shell Recents `screen=4 rot=0`.
  - `kill -9` app foreground → shell `nv_set_rotation(rot_before)` → Home
    `screen=1 rot=0`; Back trong DOOM (DOOM tự thoát) cũng về Home dọc 0°.
  - Ảnh chụp Home sau test `out/remove-preview/device-rotfix-home.png`
    (1080×2340); đã dọn vtouch/tiến trình test.
- **Build/flash:** boot `out/boot-nova-native-rotfix.img` sha
  `a97bf975c20c7e8bf0ba625cade531566304952d6f1427a96a238ff523b034c4`
  (41.975.808 B, initramfs `a7d7cf5e…` 22.408.214 B — giữ nguyên danh sách
  file ảnh full trước, `NATIVE_MEDIA=1` + offline_voice), flash recovery
  VERIFIED, BCB p50 zero; backup p76 cũ (`1d80b8f1…`) tại
  `D:\backups\violet-before-flash-rotfix-20261221\`.


### 15.40 Phông chữ dùng menu `.vqe` & Ngày giờ theo thư viện nâng cấp (2026-12-22)

- **Phông chữ (Cài đặt → Hiển thị → Tùy chỉnh → Phông chữ):**
  `A_FONT_FAMILY` không còn xoay vòng mà gọi `vq_dt_open_font()` (trong
  `tools/shell-vq/datetime_vq.c`) để mở popup bằng
  `vqeafengine-menu-0.1.0.vqe` (`qeaf_menu.h`): select field “Phông chữ” +
  danh sách 4 phông (`Roboto`, `Montserrat`, `Ubuntu`, `DejaVu Mono`), dấu
  check ở phông hiện tại; chạm một dòng gọi `nv_font_family_set()` ghi
  `/opt/state/font_family`, toast `Phông chữ: …` và đóng popup; chạm ngoài
  hoặc Back đóng không đổi. Preview host: `SHELL_SCREEN=font-menu` hoặc
  `datetime-font`.
- **Header VQEAFEngine nâng cấp:** mirror lại byte-for-byte
  `tools/qeaf/include/qeaf_date_picker.h` (`580d71b9…`, 30.733 B) và
  `qeaf_time_picker.h` (`95f938c8…`, 34.399 B) từ `dist/vqe`; bản mới thêm
  `ime_active`, `qeaf_cal_edit_start/set_text/key`,
  `qeaf_tp_edit_start/set_text/key` và vẽ lại bút chì.
- **Ngày & giờ — nhập tay bằng bút chì:**
  - `datetime_vq.c` gọi `qeaf_cal_touch_api()` / `qeaf_tp_touch_api()` thay
    cho `qeaf_cal_touch`/`qeaf_tp_touch`, nên chạm bút chì đặt `editing=1`
    (kể cả không có hệ IME ABI v8) và dialog hiển thị `edit_text` + con trỏ.
  - Khi editing, dialog dời lên phía trên shared OS numeric keypad
    (`vq_kb_draw_geo`, `kb_layout(1, SDP(24), 0)`): hàng số 0–9, `- / : .`,
    `ABC` đổi sang trang chữ để nhập A/P/M, backspace, Enter; tap bàn phím
    xử lý trong `dt_kb_tap()` → `dt_edit_feed()` → `qeaf_*_edit_key()`.
  - Enter/OK commit text vào `selected` (ngày) hoặc `hour/minute` (giờ); text
    sai hiện toast `Ngày/Giờ không hợp lệ` và giữ chế độ nhập; Back/Esc huỷ
    nhập trước khi đóng dialog; tap ngoài đóng dialog.
- **Kiểm thử:** host `SHELL_DT_TEST=1` → `DATETIME_PICKER_TEST_PASS fails=0`
  (thêm chọn phông, keypad nhập `2026-03-15`, `18:45`, `7:30p → 19:30`).
  Ảnh host: `out/dt-preview/{font-menu,font-menu-dt,date-edit,time-edit}.png`.
  Trên máy thật: menu phông chữ chọn Montserrat (`font_family=1`) rồi trả
  Ubuntu (`2`); bút chì Ngày mở bàn phím số và tap phím đổi text
  (`out/remove-preview/device-font-menu-device.png`,
  `device-date-edit-device.png`, `device-date-edit-key-device.png`).
- **Build/flash:** shell `ad193019f46a9b996af2e2e75319b45c449f3163a8f45a5be8511e701a137362`
  (8.935.248 B); initramfs `out/native/initramfs-nova-native-fontmenu.cpio.lzma`
  sha `905cc5c3…` (22.411.000 B, cùng bố cục file + `NATIVE_MEDIA=1` +
  offline_voice); boot `out/boot-nova-native-fontmenu.img` sha
  `76f739dab01dc9644e62113b8c67ad4c87fd09998c248881fb8cc2e84c408149`
  (41.979.904 B) — flash recovery **VERIFIED**, BCB p50 zero; backup p76 cũ
  (`a97bf975…`) tại `D:\backups\violet-before-flash-fontmenu-20261221\`.


### 15.41 GPU rendering backend cho VQE / Nova UI (2026-12-22)

- **VQE (`tools/vqgraphies` + `tools/vqg`):** `src/vqg_gles.{c,h}` triển khai
  backend EGL surfaceless + GLES2 offscreen FBO qua Mesa Zink -> Vulkan loader
  1.4.363 -> Turnip KGSL. Shader SDF vẽ rounded rect, border, gradient, circle,
  line, arc; shader texture vẽ mask A8 (glyph/icon, có shear italic) và ảnh
  mode 1/2/3; cache texture; state clip chữ nhật/bo góc + group opacity; đọc
  FBO về canvas `0x00RRGGBB`.
- **Chọn backend:** `VQG_BACKEND=cpu` (mặc định) hoặc `gles`; nếu EGL init,
  present lỗi hoặc cây có `VQE_NODE_PATH` thì `vqe_display_refresh()` tự vẽ
  CPU toàn frame. `vqe_draw.c` / `vqe_font.c` có nhánh `c->gpu` cho từng
  primitive/glyph; `vqe_path.c` chưa có shader GPU nên fallback CPU.
- **Nova UI C kit (`tools/ui-kit/nova-ui.c`):** build với `-DNOVA_UI_GLES`
  để `nv_present()` gọi `vqg_gles_blit_frame()` (GPU upload canvas + shader +
  readback); static build mặc định không bật macro = CPU fallback. Rust
  `native/crates/nova-ui` tối giản vẫn CPU.
- **Firmware:** dùng firmware `vendor.img` LineageOS 23.2 (`a630_sqe.fw`
  32136 B `36298bd5...`, `a612_zap.elf` `ed92b6f1...`); firmware MIUI cũ gây
  CP page fault. Runtime GPU được đóng vào initramfs khi `NATIVE_GPU=1`:
  `libEGL`, `libGLESv2`, `libgallium-26.3.2`, `libvulkan.so.1.4.363`,
  `libvulkan_freedreno`, `libdrm`, ICD JSON và test
  `vqg_gles_test`/`gles_frame_test`/`kgsl_vk_probe`.
- **Kiểm thử:** `vqg_gles_test` CPU vs GPU khớp ảnh (lệch 0.85% pixel >8/255,
  mean_abs 0.37), GPU busy avg 28.4% (max 37%), clock 290 MHz, `gpu-usr`
  34.4→36.3°C; CPU 24.9 FPS vs GPU 16.1 FPS (GPU chậm hơn do per-draw
  Zink/Turnip + readback, CPU vẫn mặc định). Ảnh boot GPU dựng sẵn sha256
  `30096bb0...` (chưa flash trong phiên này). Chi tiết:
  `docs/GPU_ACCELERATION_AARCH64.md`, `docs/performance/GPU_ACCELERATION_REPORT.md`.
