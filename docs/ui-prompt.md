# Prompt spec UI launcher

Prompt ngắn để giao việc chỉnh giao diện launcher cho AI/agent. Chi tiết đầy
đủ nằm trong [ui.md](ui.md); file này chỉ giữ các ràng buộc bắt buộc.

---

Bạn đang sửa giao diện launcher của NovaLinux (repo `LinuxViolet`), chạy trực
tiếp DRM/KMS trên Redmi Note 7 Pro, màn **1080×2340**. Code là C thuần:
`tools/launcher/launcher.c` + bộ kit `tools/ui-kit/nova-ui.{c,h}`. Không
LVGL, không libm, không thư viện đồ hoạ. **Quy tắc font (2026-12-20):** mặc
định dùng font outline/TrueType (Roboto TTF qua `nv_text`/`nv_textw`) cho
giao diện; **không dùng font pixel/bitmap/8×8/8×16 khi thiết kế, trừ khi nhà
phát triển yêu cầu rõ ràng**. Bảng bitmap 8×16 sinh từ Roboto
(`gen_font_roboto.py`) chỉ là fallback kỹ thuật khi thiếu TTF, không phải lựa
chọn thiết kế; đổi font fallback thì sinh lại bảng, không sửa tay. Font chữ,
cỡ chữ, độ đậm, chữ nghiêng của UI phải theo cài đặt hệ điều hành (xem mục
**Font & cỡ chữ** và [fonts.md](fonts.md)). Chi tiết rule:
`.agents/prompts/font-no-pixel-prompt.md`.

## Lưới bố cục (bắt buộc dùng)

- `1 dp = min(W,H)/360` px (3 px tại 1080, giữ nguyên khi xoay ngang); mọi
  kích thước đi qua `dp(n)`.
- Lưới nội dung **4 cột**: `margin = gutter = 16 dp`; `col_w = 210 px`;
  `col_x(i)`, `col_span(n)`. Space Apps dùng lưới icon **5 cột** cuộn dọc.
- Màn hình có thể xoay ngang bằng nút **Rotate** ở Control Center
  (`nv_set_rotation()` + `layout_init()`); màn nào mở được ở landscape phải
  rẽ nhánh theo `land()` (W > H), không hardcode kích thước dọc.
- Điều khiển tương tác phải nằm ngoài dải cử chỉ hệ thống, lấy hình học từ
  `nv_gesture_strip_height()`, `nv_back_strip_width()`,
  `nv_status_strip_height()` (không hardcode lại).
- Dải dọc: status bar `24 dp`, app bar `56 dp`, bottom nav `56 dp`,
  home indicator `24 dp`; `nav_y()`, `body_y()`, `body_bottom()`.
- Status bar của OS hiện **mặc định** trên mọi app; chỉ ẩn khi có chế độ ẩn
  rõ ràng (màn khoá ẩn và dùng chính sách "pull-down hiện trước").
- **Responsive UI (2026-12-31):** app phủ kín bề ngang 1080 px và bắt đầu
  ngay **dưới** thanh trạng thái (24 dp) xuống hết mép dưới — không letterbox,
  không hở lề, không để nội dung đầu bị status bar che. Nội dung tương tác
  chừa đáy `nv_hi_default_safe_bottom(W(),H())` (hoặc `nv_gesture_strip_height()`).
  App QEAF: vị trí canvas do `qeaf_host_view_rect()` quyết định (dùng chung với
  map chạm). Chi tiết: `.agents/prompts/responsive-ui-prompt.md`.

## Font & cỡ chữ (theo cài đặt OS — bắt buộc)

- **Nguồn sự thật:** [fonts.md](fonts.md). Cài đặt → Hiển thị → Tùy chỉnh hiển
  thị và Cài đặt → Trợ năng → Kích thước chữ ghi vào `/opt/state/`:
  - `font_family` `0..3` (Roboto, Montserrat, Ubuntu, DejaVu Mono; mặc định 0);
  - `font_scale` phần trăm, preset 85/100/115/130/150 (file nhận 70..200);
  - `font_weight` `0..2` (Chuẩn/Đậm vừa/Đậm), `font_italic` `0/1`;
  - `display_scale` 100/110/120 (85..130) là zoom bố cục **chỉ của shell**
    (`SDP()`), không phải cỡ chữ app.
- **App nova-ui:** gọi `nv_text`/`nv_textw` (hoặc `shell_font(px)` trong
  shell-vq) với cỡ `s` gốc; toolkit tự nhân `font_scale` và tự áp
  family/weight/italic. Không nhân đôi hệ số, không tự đọc/ghi
  `/opt/state/font_*` trong app thường (dùng `nv_font_*()` nếu cần), không áp
  `display_scale` trong app. Giá trị cache theo tiến trình: app đang mở nhận
  thay đổi sau khi mở lại; shell áp dụng ngay.
- **Layout:** chừa chỗ và đo bằng `nv_textw()`/`vqe_font_width()`/`trunc()`;
  chịu được 85–150% không tràn/cắt chữ quan trọng. `nova-ui` không auto
  fallback glyph; chọn family có glyph tiếng Việt (Roboto an toàn; Ubuntu có
  thể ra `?`). Icon Material qua `nv_icon()` không đổi kiểu.
- **QEAF:** chỉ nhận `qeaf_font_scale_percent()` (ABI v8, kẹp 85–150, mặc
  định 100, đọc một lần lúc khởi động) và nhân mọi cỡ chữ theo; ABI v8/v9
  **chưa** có API `font_family`/`font_weight`/`font_italic` nên không được
  tuyên bố QEAF theo các cài đặt đó.
- **Kiểm chứng:** preview/ảnh chụp ở 85/100/150% không cắt chữ; đổi
  family/weight/italic trên shell và app native thấy đúng sau khi mở lại app;
  `font8x16`/`font8x8` chỉ còn là fallback.

## Quy tắc code

- Không hardcode toạ độ px cho thành phần mới; khai báo trong hàm `*_geo()`
  của màn hình và **dùng chung cho cả vẽ lẫn hit-test**.
- Tôn trọng vùng cử chỉ của `nova-ui.c`: mép trái/phải (Back), đáy
  (Home/Recents), đỉnh (Control Center), vuốt ngang = chuyển trang, vuốt dọc
  = cuộn nội dung (bước nhỏ, khác bước chuyển trang).
- Kéo-thả dùng chuỗi `NV_EV_LONG` → `NV_EV_DRAG` → `NV_EV_DROP` của
  `nv_poll()` (không tự đọc evdev); trạng thái bền vững ghi vào
  `/opt/state/` (vd. dock ở `/opt/state/dock`).
- Slider (độ sáng, âm lượng trong Control Center) đăng ký vùng bằng
  `nv_capture_region()` để nhận luồng `NV_EV_DRAG`/`NV_EV_DROP` liên tục
  thay vì tap/gesture; chỉ ghi state khi nhả tay và khoá thanh mục tiêu
  trong một lần kéo.
- Bàn phím ảo (khi thêm/sửa): dark palette, toolbar icon tròn, phím chữ có
  ký hiệu phụ; dùng `kb_geo()` chung cho vẽ và hit-test; Back đóng bàn phím
  trước; glyph lấy từ bộ icon VPEPixel. Hàng cuối có phím **VI/EN** bật bộ
  gõ Telex tiếng Việt (`kb_vi`, lưu `/opt/state/kb_vi`; quy tắc ở mục 13
  của `ui.md`); Telex chỉ chạy ở chế độ nhập văn bản, không chạy cho mật
  khẩu Wi-Fi/URL. Bàn phím là **IME mặc định của OS**: app khác xin nhập
  qua `/run/nova-ime.sock` (`TEXT` → `OK <chuỗi>` / `CANCEL`).
- Icon ứng dụng vẽ bằng glyph vector trong `app_glyph()` (mượt ở mọi cỡ);
  icon chrome nhỏ lấy từ `icons/nova_icons.h` qua `icon_blit()`/`icon_center()`.
  Glyph pixel mới phải vẽ trong VPEPixel (`tools/make_nova_icons.py`) rồi
  chạy lại `tools/launcher/gen_icons.py`.
- Chữ dài phải cắt bằng `trunc()` theo bề rộng pixel; tiếng Việt có dấu vẽ
  bằng bảng dấu sẵn có trong `nova-ui.c` (đừng quay lại chuyển thành ASCII);
  ký tự Latin khác không ánh xạ được in thành `?` (đừng thêm font mới nếu
  chưa được yêu cầu).
- Giữ bảng màu `NV_*` trong `nova-ui.h`; trạng thái bật dùng `NV_ACCENT`.
- Không đổi hành vi hệ thống (store, cài app, state file, gesture) trừ khi
  được yêu cầu.

## Các màn hình

`HOME` là pager **2 space** (dashboard / apps, vuốt ngang, 2 chấm chỉ báo):
dashboard gồm đồng hồ lớn, widget Now Playing, search bar, card System +
Today + Battery; apps là lưới icon 5 cột cuộn dọc + dock. `SETTINGS` (danh
sách cài đặt, mở từ shortcut) và `SETTING` (chi tiết từng mục: about, update,
storage, language, datetime, sleep, wifi, bluetooth, mobile, hotspot,
battery), `WIFI` (quét/nối mạng), `FILES`/`VIEW` (quản lý và xem tệp),
`PROMPT` (action sheet: cài/chạy gói `.qeapp`/`.vqea`/`.vqea-run`, menu app
có submenu Shortcuts, xác nhận gỡ), `APPINFO`, `BROWSER` (fallback viewer;
shortcut Browser chạy app `nova-browser` trong `tools/browser/` với trang chủ
kiểu browser launcher: search pill, chips, lời chào, ô AI gradient, lưới
shortcut 4×2, card trợ lý, recent tabs, thẻ tin đề xuất và bottom nav 5 mục), `STORE`,
`BUSY`, `CONFIRM`, `RESULT`, `LOCK`, `QUICK` (Control Center: 2 thanh dọc
sáng/âm lượng, card media, 8 nút tròn, card pin), `RECENTS`. Sheet overlay
**"Use USB for"** (charge / MTP / tether) tự mở khi cắm cáp và mở tay từ
Settings → Hotspot → USB options; xem [usb.md](usb.md).

Trạng thái ngủ: `screen_timeout`/`deepsleep`/`bedtime` ở `/opt/state/`
(xem ui.md §9). Đồng hồ hệ thống khôi phục từ `/opt/state/time` lúc boot.

## Kiểm chứng bắt buộc

1. Preview trên host: `bash tools/launcher/preview.sh` → xem
   `tools/launcher/preview-out/*.png` (hoặc `ascii.py file.ppm`).
2. Build cho máy: `bash tools/build-ui.sh` (aarch64, phải không lỗi).
3. Chỉ flash khi người dùng xác nhận; nêu rõ thay đổi trước khi ghi phân vùng.

## Định nghĩa hoàn thành

- Bố cục đúng lưới, không tràn/đè giữa các vùng và không che vùng cử chỉ.
- Hit-test khớp hình vẽ cho mọi thành phần chạm được.
- Preview đủ màn hình bị ảnh hưởng + build aarch64 sạch.
- Cập nhật `docs/ui.md` nếu thay đổi thông số bố cục.
