# Nova Browser (Rust) — trình duyệt hệ thống cho NovaLinux

> Cập nhật gần đây của trình duyệt dự phòng C (menu ngữ cảnh, UI Chrome-like,
> metadata/favicon, copy/paste) được gom tại
> [nova-browser-c-updates.md](nova-browser-c-updates.md).

Trạng thái tổng hợp và bằng chứng đo trên thiết bị: xem
[BROWSER_AUDIT.md](BROWSER_AUDIT.md). Tài liệu này mô tả kiến trúc, cách
build/deploy và các giới hạn đã biết của `tools/browser-rs`.

## 1. Thành phần

| Thư mục | Nội dung |
|---|---|
| `tools/browser-rs/` | Workspace Rust của trình duyệt mới (`nova-browser`) |
| `crates/nova-browser/` | Ứng dụng: chrome, NTP, overlay, bàn phím, vòng lặp sự kiện, debug channel |
| `crates/browser-engine/` | Quản lý Chromium trong chroot + client CDP (WebSocket tự viết) |
| `crates/browser-ui/` | Lớp an toàn mỏng trên `nova-ui`: vẽ, text, ảnh, bàn phím ảo, icon Material qua `nv_icon` |
| `crates/browser-core/` | Store bền vững (settings/session/bookmarks/history/shortcuts), phân giải URL, gợi ý |
| `native/vui.c` | Shim C nối Rust với `nova-ui.c` / `nova-status.c` của `tools/ui-kit` |
| `tools/browser/` | Trình duyệt C cũ (WML/QuickJS) — fallback, không bị thay thế |
| `/opt/test/nova-browser.c` | Bản C fallback đang giữ trên máy |

Không dùng GTK/WebKit/WebView, không LVGL, không render HTML bằng tay. Trang
web do Chromium/Blink (V8) render; UI Nova là Rust vẽ trực tiếp qua DRM/KMS
bằng `nova-ui`.

## 2. Engine

- Chromium **158.0.8127.107** aarch64 (Alpine 3.25) nằm trong chroot bền vững
  `/opt/chromeroot`. Chạy `--headless=new --no-sandbox --disable-gpu
  --disable-dev-shm-usage --remote-debugging-port=9222` (chỉ
  `127.0.0.1:9222`, không mở ra RNDIS), `--window-size=1080,2200`,
  `--user-data-dir=/root/nova-profile`, `--lang=vi`.
- `browser-engine` mount `proc/sys/dev/dev-shm` cho chroot, copy
  `resolv.conf`, rồi nói chuyện CDP qua WebSocket tự cài (RFC 6455) — không
  thêm crate websocket/tokio.
- Luồng hoạt động: `PUT /json/new` tạo tab → `Page.enable` →
  `Emulation.setDeviceMetricsOverride` + `setUserAgentOverride` +
  `setTouchEmulationEnabled` theo chế độ web (xem mục 3) → `Page.navigate`;
  frame lấy qua `Page.startScreencast` (JPEG 864×1680 @ quality 58, UI
  phóng lên đúng khung nội dung 1080×2100), ack từng frame; input gửi bằng
  `Input.dispatchTouchEvent` (chế độ di động) hoặc `dispatchMouseEvent` /
  `mouseWheel` (chế độ máy tính) / `insertText` / `dispatchKeyEvent`; sự kiện
  `frameNavigated`, `loadEventFired`, `frameStarted/StoppedLoading`,
  `javascriptDialogOpening`.
- Khi spawn Chromium, tiến trình cha đóng fd 3..1024 (`pre_exec`) để Chromium
  không giữ fd DRM của app; nếu không, shell không lấy lại DRM master được sau
  khi app thoát.
- HTTP `/json/*` đọc theo `Content-Length` với timeout 3 s (DevTools giữ
  keep-alive nên đọc tới EOF sẽ treo).

## 3. UI và điều khiển

- Palette theo spec Fluent Minimal (bg `#F7F8FA`, surface `#FFFFFF`,
  primary `#4285F4`, accent `#7C4DFF`, text `#202124`, secondary `#70757A`,
  border `#E4E7EC`; dark bg `#17191F`, surface `#22252D`), chế độ
  System/Light/Dark.
- **Chrome dưới đáy** (kiểu Vivaldi): status bar trên cùng; thanh điều hướng
  dưới gồm Back, Forward, Search (nút tròn mở omnibox), tab counter, Menu.
  Nội dung web chạy từ ngay dưới status bar tới trên thanh này; không còn
  omnibox/reload trên đầu trang. Nút Back gọi `history.back()`, Forward gọi
  `history.forward()`, tab counter mở overlay Tabs.
- **NTP (trang mới):** nền cam gradient, hàng trên (crown, avatar, settings,
  tab), banner “NOVA WEB”, thanh tìm kiếm có mic/QR, speed dial 7 lối tắt +
  nút Thêm, thẻ “Lần duyệt web trước”, toggle “Tin tức · Đang ẩn”, thanh dưới
  Back/Forward/Search/Tabs/Menu. Icon tab góc phải mở Tabs; gear mở Cài đặt;
  ô tìm kiếm mở omnibox.
- **Icon:** dùng **Google Material Icons** qua `nv_icon()` /
  `MaterialIcons.ttf` (`browser_ui::icon`), không vẽ tay vector cho các nút
  chính.
- Omnibox: nhận URL hoặc từ khoá; `to_target()` phân giải scheme/domain, nếu
  là từ khoá thì tìm bằng engine đang chọn; gợi ý lấy từ bookmark + history
  (bật/tắt trong Settings), chạm gợi ý để mở.
- Bàn phím ảo QWERTY + trang số/ký hiệu, Shift, Space, Enter, `del`
  (Backspace); gõ vào omnibox.
- Menu (bottom sheet tối): 4 quick action màu (Lịch sử, Tải xuống, Dấu
  trang, Xoá dữ liệu), 4 card thao tác (Thẻ mới, Đánh dấu, Trang chủ, Tải
  lại), toggle **Xem bàn máy tính**, list Đóng thẻ / Giới thiệu, nút Cài đặt
  cuối sheet.
- Tabs: lưới 2 cột tối đa 6 thẻ preview, thẻ active viền xanh `#1ED760`, nút
  tìm kiếm/more trên đầu, nút `+` xanh và `Xong` dưới đáy; chạm thẻ để chuyển,
  X để đóng.
- Chế độ web: mặc định là **web di động** (viewport 1080×2100, UA
  `... Android 13; Pixel 7 ... Mobile Safari/537.36`, touch emulation bật,
  input chạm). Chọn "Chế độ máy tính" trong menu để chuyển sang **web máy
  tính** (viewport 1280×2488, UA desktop Linux x86_64, tắt touch, input chuột
  + `mouseWheel` cho vuốt cuộn); trang hiện tại tự tải lại, lựa chọn lưu vào
  `settings` (`desktop=0/1`) và áp dụng ngay từ lần điều hướng đầu khi mở app.
- Mượt mà: screencast JPEG 864×1680 quality 58 (UI phóng lên 1080×2100) thay
  vì stream full-res, giảm băng thông CDP và thời gian decode mỗi frame.
- **Tối ưu download (2026-12-17)**: khi có download đang chạy, vòng lặp UI
  không còn ép `dirty` + `wait(0)` mỗi vòng (trước đây render + present toàn
  màn hình 1080×2340 liên tục, chiếm CPU/DRM và làm Chromium tải chậm); spinner
  và thanh tiến trình chỉ vẽ lại tối đa ~10 fps (100 ms/lần), còn `dirty` từ
  `DownloadProgress` chỉ bật khi trạng thái đổi (tiến trình byte đến được cập
  nhật theo nhịp spinner). Vòng chờ khi overlay Downloads/mở app là 80 ms thay
  vì 120/250 ms để tiến trình mượt.
- Overlay: Tabs (lưới 6 thẻ), Bookmarks (sheet tối, search, mở/xoá), History
  (sheet tối, nhóm “Hôm nay”, mở/xoá/xoá lịch sử), Downloads (xem mục dưới),
  Settings (engine, theme, gợi ý, xoá lịch sử, cookie, cache, About, Dấu
  trang, vị trí tải xuống), About, Context (menu nhấn giữ).
- **Download manager** (`crates/browser-download` + `Overlay::Downloads`):
  - `DownloadManager`/`Download`/`DownloadState` quản lý active/completed/
    canceled; unit test trong crate.
  - CDP Page + browser-level: `Page.downloadWillBegin/Progress` và
    `Browser.downloadWillBegin/Progress` (browser connection bật
    `eventsEnabled: true`); `Browser.cancelDownload` để huỷ.
  - Row đang tải có thanh tiến trình + % + kích thước + nút huỷ; row hoàn tất
    có kích thước, chạm để mở/cài `.qeapp`/`.vqea`, nút xoá file; nút “Xoá khỏi
    danh sách” chỉ dọn row đã xong.
  - Thư mục lưu `/opt/state/nova-browser/Downloads` hoặc
    `/opt/state/Downloads`; `Page/Browser.setDownloadBehavior` trỏ vào
    `/opt/state` đã bind trong chroot Chromium. File hoàn tất còn được quét
    thư mục mỗi giây để bù sự kiện (và ảnh tải thủ công).
  - Chi tiết: [downloads.md](downloads.md). CDP không có pause/resume download
    nên chỉ hỗ trợ huỷ.
- Cử chỉ/vòng đời: vuốt trái/phải = chuyển trang, lên/xuống = cuộn (gửi
  `window.scrollBy`), back = lịch sử; nút Home (cử chỉ) ghi
  `/opt/state/after_app`, `sync()`, `ui_release()`, `SIGSTOP`; shell hiện
  home, chạm icon = `SIGCONT` và app tự `ui_init()` lại. Kéo từ cạnh trên
  (notif) cũng suspend với `after_app=control` để shell mở Trung tâm điều
  khiển (`shell_core.c` ánh xạ `control` → `S_CONTROL`). Phím nguồn 116 thoát
  app; phím volume 114/115 chỉnh `/opt/state/volume` (±10, hiện toast) và
  shell áp gain tai nghe tương ứng khi card âm thanh có mặt.

## 4. Dữ liệu bền vững

Thư mục `/opt/state/nova-browser/` (ghi atomic tmp + rename):

| File | Nội dung |
|---|---|
| `settings` | `engine=`, `theme=`, `suggest=`, `desktop=` |
| `session` | `active=` + danh sách `url=` (khôi phục tab khi mở lại) |
| `bookmarks` | `title<TAB>url` |
| `history` | `url<TAB>title<TAB>epoch`, tối đa 500 mục |
| `shortcuts` | Quick access mặc định (Google, YouTube, Wikipedia, …) |

Lịch sử/đánh dấu/tuỳ chọn được ghi ngay khi thay đổi; session ghi khi
navigate và khi thoát.

## 4.1 YouTube app mode

`/usr/bin/nova-youtube` chạy:

```sh
NOVA_URL=https://m.youtube.com/ NOVA_APP_MODE=youtube /usr/bin/nova-browser
```

Trong mode này browser khóa một tab vào URL đó, **không đọc/ghi session** của
trình duyệt thường, bỏ toolbar/tab bar/omnibox và vẽ bottom bar native
Back/Home/Reload. Chromium profile/cookie dùng chung nên đăng nhập YouTube vẫn
giữ. Sau lần điều hướng đầu, app gọi `Page.resetNavigationHistory` để bỏ entry
`about:blank`, nên Back ở trang chủ không mở trang trắng. Wrapper
`/usr/bin/nova-youtube` nằm trong danh sách `job_aware()` của shell, nhận
`NOVA_SHELL_JOB=1`: cử chỉ Home suspend app (`SIGSTOP`) và chạm lại tile resume
đúng PID/URL. Chi tiết và giới hạn: [youtube.md](youtube.md).

## 5. Build và deploy

Yêu cầu: WSL/Linux có Rust + target `aarch64-unknown-linux-gnu`,
`aarch64-linux-gnu-gcc-12`, `aarch64-linux-gnu-ar`; máy chạy NovaLinux truy
cập được qua RNDIS `root@192.168.42.1` (dropbear), có `sshpass` nếu dùng
mật khẩu.

```sh
cd tools/browser-rs
sh scripts/build.sh            # -> target/aarch64-unknown-linux-gnu/release/nova-browser (+sha256)
SSHPASS=... sh scripts/deploy.sh
# trên máy (chỉ lần đầu hoặc khi cần dựng lại chroot):
ssh root@192.168.42.1 'sh -s' < scripts/setup-chromeroot.sh
```

`deploy.sh` chỉ thay `/usr/bin/nova-browser`; bản C fallback
`/opt/test/nova-browser.c` (và bản trong `/root/build/rootfs`) được giữ
nguyên, không bao giờ ghi đè. Không flash gì trong quy trình này.

Khởi chạy: từ shell chạm icon Browser (lưới home hoặc dock), hoặc
`/usr/bin/nova-browser` khi đang ở foreground.

## 6. Debug channel (giống shell)

Ứng dụng đọc `/opt/state/debug/cmd` (một dòng lệnh, file bị xoá sau khi đọc):

```
tap X Y            url <url|từ khoá>      swipe up|down|left|right|back|home|recents
key 116            reload                  retry|boot            state
```

`state` ghi `/opt/state/debug/state.txt` với:
`screen= tabs= active= loading= engine= kb= overlay= url= title= text= err=`.
`want_frame` → `frame.ppm` (dump toàn màn hình) để kiểm chứng pixel.

## 7. Giới hạn đã biết

- **Không sandbox**: thiết bị chạy root, Chromium dùng `--no-sandbox`. Site
  isolation vẫn ở mức process của Chromium nhưng renderer không được sandbox
  bằng user namespace — xem mục Blocked trong audit.
- `--disable-gpu`: chưa có userspace GPU ổn định; compositor chạy CPU
  (SwiftShader cho WebGL).
- Chưa có PDF viewer, Passwords, Incognito, quyền theo site, Extensions,
  DevTools/developer mode; chưa có pause/resume download (CDP không hỗ trợ).
- Back dùng `history.back()`, Forward dùng `history.forward()`; tab switcher
  hiển thị tối đa 6 thẻ (chưa có cuộn vô hạn).
- Chưa đo benchmark hiệu năng (RAM/CPU/FPS) một cách chính thức.
- Video/DRM/codec chưa được kiểm chứng; bản Chromium Alpine có thể thiếu
  codec độc quyền.
- TLS do Chromium xác thực (không có bypass trong app); thời gian hệ thống
  phải đúng để cert hợp lệ.
- Trạng thái engine dựa trên CDP; nếu Chromium chết, app báo
  "Chromium đã dừng" và cho `retry` (debug) / nút thử lại ở màn splash khi
  lỗi boot.

## Bản build hiện tại (2026-12-16)

- UI Vivaldi-style + download manager (`browser-download`) + Material Icons
  đã build vào ảnh `out/boot-novalinux.music-app.img` (SHA-256
  `0ccaba55d14d9f9ee881dc32a282ce2620b1746b857a677d599af84dac84949f`).
- Binary `/usr/bin/nova-browser` trong initramfs: SHA-256
  `3031db97c3fb08b22dcc65b3ee569663f3a4b02cf17407cf532d31d7ee86b765`.
- Nhật ký theo ABI/SDK: [../CHANGELOG.md](../CHANGELOG.md).

## Toàn màn hình video (2026-12-15)

- Khi phần tử web vào fullscreen (nút mở rộng của YouTube...), Chromium
  headless đổi bề mặt screencast sang cửa sổ mặc định 800x600 (sau khi
  thoát là kích thước cửa sổ thô 1073x2100), khiến video bị thu nhỏ/lệch
  và ánh xạ chạm sai hoàn toàn. Trình duyệt phát hiện bằng cách poll
  `document.fullscreenElement` (mỗi 600 ms, và ngay khi frame lệch khỏi
  360x700); khi trạng thái đổi (cả vào lẫn ra) nó khởi động lại screencast
  để áp lại device-metrics, frame trở về đúng viewport.
- Ở chế độ fullscreen: ẩn toolbar + thanh trạng thái, trang được
  aspect-fit phủ toàn panel (đen hai đầu), mọi chạm map theo vùng
  aspect-fit đó. Long-press menu, pinch-zoom và cử chỉ cuộn trang bị
  chặn; cử chỉ Back thoát fullscreen trước (`document.exitFullscreen()`),
  Back tiếp theo mới điều hướng. Nút thu nhỏ của player và nút này đều
  hoạt động trên máy thật (đã kiểm chứng vào/ra bằng cả nút player lẫn
  cử chỉ Back).
- Bài học build: tuyệt đối không chạy `make_rootfs.sh | head` — `head`
  đóng pipe sớm làm script chết giữa chừng (thiếu cargo nếu chạy bash
  không-login), `repack_shell.sh` đóng gói cây rootfs dở dang (shadow
  còn `root:*`, thiếu app) và boot.img đó đã từng bị flash thật. Luôn
  build bằng login shell (có cargo trong PATH), không cắt pipe, và kiểm
  chứng ramdisk trong boot.img (shadow `$6$`, đủ `nova-calendar`,
  `wpa_supplicant`...) trước khi flash.

## Trình duyệt dự phòng C: nhấn giữ ảnh để tải (2026-12-16)

- `tools/browser/main.c` (binary `nova-browser-c`, dùng khi chưa có bản
  Rust/Chromium) đã xử lý `NV_EV_LONG` trên vùng ảnh inline: hit-test dùng
  đúng `img_geom()`/`line_h_at()` như lúc vẽ, nên menu chỉ mở khi ngón tay
  nằm trên ảnh đã decode thành công (PNG/JPEG/GIF/BMP). Các vùng khác giữ
  nguyên hành vi cũ.
- Menu ngữ cảnh một hàng "Tải hình ảnh" mở gần điểm chạm, nằm gọn trong
  vùng nội dung. Icon tải dùng glyph **Material Icons** từ Google Fonts
  (`https://fonts.google.com/icons`, Apache-2.0), raster hoá từ
  `tools/ui-kit/fonts/MaterialIcons-Regular.ttf` bằng
  `tools/browser/gen_icons.py` → `tools/browser/icons_material.h` (chạy bằng
  `D:\Program\Python\python.exe`, có Pillow). Chạm ngoài menu hoặc vuốt
  cuộn/điều hướng đóng menu ngay.
- Khi chọn tải: ưu tiên copy file ảnh đã cache trong
  `/opt/state/nova-cache/img/<fnv64(url)>` (hoặc nguồn `file://`); nếu chưa
  có thì `wget` với proxy VPN (nếu bật). Tên tệp lấy từ đoạn cuối URL,
  lọc ký tự an toàn, tự thêm đuôi đúng bằng sniff magic byte; nếu trùng
  thì thêm `-1`, `-2`... Đích là `/opt/state/Downloads` — cùng thư mục
  với bản Rust, để danh sách "Tải xuống" thấy chung.
- Preview host: `tools/browser/preview.c` có cảnh `context-image.ppm`
  (ảnh synthetic + menu) và `context-link.ppm` (menu liên kết) trong bộ ảnh
  khi chạy harness browser.

### Menu nhấn giữ trên liên kết

- `NV_EV_LONG` trên một dòng có `<a>` (dùng chung `line_at()` với hit-test
  ảnh) mở menu bốn mục: **Mở trong thẻ mới** (nền), **Mở trong nhóm thẻ
  mới**, **Mở trong thẻ mới và chuyển đến**, **Mở trong thẻ ẩn danh**.
  Icon các mục lấy từ bộ Material Icons sinh bởi `gen_icons.py`.
- `struct tab` có thêm `group` (0 = không nhóm) và `incognito`. Thẻ mở nền
  (`tab_open_bg()`) chỉ lưu URL, tải khi chuyển tới. Thẻ ẩn danh không ghi
  vào `/opt/state/nova-history`; danh sách thẻ hiện hậu tố `· Ẩn danh` hoặc
  `· Nhóm N`. Nhóm được cấp id tăng dần, chưa có giao diện gộp thẻ riêng.
- `javascript:`, `mailto:` và `tel:` không mở menu liên kết.

## Giao diện trình duyệt C: gọn hơn, đồng bộ Material Icons (2026-12-16)

- `tools/browser/main.c`: thay toàn bộ glyph vẽ tay (`ic_search`, `ic_home`,
  `ic_tabs`, `ic_chevron`, `ic_lock`, `ic_reload`, `ic_dots`, ...) bằng mask
  Material Icons sinh từ `gen_icons.py`. `material_icon()` blit theo từng
  đoạn ngang liên tiếp để giảm số lần ghi framebuffer khi cuộn trang.
- Chrome toolbar cao 48 dp (thay 56), thanh địa chỉ pill 36 dp bo tròn,
  host in đậm và phần path mờ đi; icon ẩn danh hiện trong pill, badge số
  thẻ nằm cạnh icon Tabs. Bottom nav 52 dp, Active pill phía sau icon +
  nhãn; overflow menu 44 dp/hàng kèm icon. Start page: ô tìm kiếm 44 dp,
  chips 32 dp, nhịp dọc chặt hơn nhưng vẫn đủ vùng chạm.
- Không tính năng nào bị bỏ: Home/chips/shortcuts/recent, toolbar
  back/forward/reload/address/tabs/menu, Bookmarks/History/Tabs, menu 8
  mục (bookmark, cache, VPN, Exit), gesture, context menu ảnh và liên kết,
  thẻ nền/nhóm/ẩn danh. Hit-test dùng chung `*_geo()` nên vẫn khớp hình vẽ.
- Preview host: `home.png`, `page.png`, `menu.png`, `tabs.png`,
  `history.png`, `page-light.png` và các cảnh context menu đều được render
  lại từ `tools/browser/preview.c`.

## Metadata trang web và favicon (2026-12-16)

- `browser.h`/`wml.c`: `Doc` lưu `favicon` (`<link rel="icon">`),
  `description`, `og_title`, `og_image`, `theme_color` (`#RRGGBB`). Bộ parse
  đọc thuộc tính `<meta name|property content>` và `<link rel href>` bằng
  `tag_attr()` riêng; các thẻ head không sinh dòng văn bản. Giá trị đầu tiên
  được ưu tiên, entity HTML được decode.
- `wml.c` xếp hạng ứng viên kiểu Chrome: bỏ `mask-icon`, ưu tiên
  `rel=icon`/`shortcut icon`, cộng điểm PNG và `sizes=32x32/48x48`, trừ điểm
  SVG; `fav_score` reset mỗi lần parse. `Doc` lưu thêm điểm này.
- `main.c`: cache tối đa 16 favicon trong `/opt/state/nova-cache/favicon`,
  **khoá theo URL icon** để fallback cũ không che icon mới. Tải bằng wget
  (có proxy VPN); PNG decode trực tiếp, ICO chọn entry lớn rồi decode payload
  PNG/DIB. failed URL được nhớ; SVG/data/blob vẫn rơi về glyph Material
  (`history`/`tabs`) hoặc chữ cái đầu trên nền màu thương hiệu.
- Trang hiện tại dùng icon từ metadata; shortcut/history/bookmark dùng
  `scheme://host/favicon.ico`. `struct tab` lưu icon riêng nên thẻ đã tải
  vẫn hiện đúng favicon khi chuyển thẻ. Favicon được vẽ trong: thanh địa chỉ
  (sau icon khoá), ô shortcut trang chủ, Recent pages, Bookmarks và Tabs.
- `og:title` được dùng làm tiêu đề trang/thẻ/lịch sử khi có; `theme-color`
  pha nhẹ (14%) vào nền toolbar. `description` và `og_image` đã được parse,
  sẵn để dùng cho card xem trước sau này.
- Preview host `tools/browser/preview.c` seed cache theo icon URL và dùng
  trang mẫu có `mask-icon`, SVG, `apple-touch-icon`, PNG 32×32 để kiểm chứng
  xếp hạng; log in ra `meta: favicon=... og=... desc=... theme=...`. Cảnh
  `tabs-meta.png` đối chiếu favicon giữa thẻ hiện tại và thanh địa chỉ.
