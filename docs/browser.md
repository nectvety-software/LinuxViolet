# Nova Browser (Rust) — trình duyệt hệ thống cho NovaLinux

Trạng thái tổng hợp và bằng chứng đo trên thiết bị: xem
[BROWSER_AUDIT.md](BROWSER_AUDIT.md). Tài liệu này mô tả kiến trúc, cách
build/deploy và các giới hạn đã biết của `tools/browser-rs`.

## 1. Thành phần

| Thư mục | Nội dung |
|---|---|
| `tools/browser-rs/` | Workspace Rust của trình duyệt mới (`nova-browser`) |
| `crates/nova-browser/` | Ứng dụng: chrome, NTP, overlay, bàn phím, vòng lặp sự kiện, debug channel |
| `crates/browser-engine/` | Quản lý Chromium trong chroot + client CDP (WebSocket tự viết) |
| `crates/browser-ui/` | Lớp an toàn mỏng trên `nova-ui`: vẽ, text, ảnh, bàn phím ảo, icon vector |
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
- Chrome: status bar, toolbar (Back, omnibox pill, reload/stop, tab counter,
  menu), tab bar dạng overlay, không dùng icon bitmap — icon vẽ vector.
- NTP: logo, ô tìm kiếm, **chip chọn engine** (chạm để xoay
  Google/Bing/DuckDuckGo/Brave, lưu `settings`), quick access, "Truy cập gần
  đây".
- Omnibox: nhận URL hoặc từ khoá; `to_target()` phân giải scheme/domain, nếu
  là từ khoá thì tìm bằng engine đang chọn; gợi ý lấy từ bookmark + history
  (bật/tắt trong Settings), chạm gợi ý để mở.
- Bàn phím ảo QWERTY + trang số/ký hiệu, Shift, Space, Enter, `del`
  (Backspace); gõ vào omnibox.
- Menu: Trang chủ, Đánh dấu, Dấu trang, Lịch sử, Cài đặt, **Chế độ máy tính:
  Bật/Tắt**, Tải lại, Đóng tab.
- Chế độ web: mặc định là **web di động** (viewport 1080×2100, UA
  `... Android 13; Pixel 7 ... Mobile Safari/537.36`, touch emulation bật,
  input chạm). Chọn "Chế độ máy tính" trong menu để chuyển sang **web máy
  tính** (viewport 1280×2488, UA desktop Linux x86_64, tắt touch, input chuột
  + `mouseWheel` cho vuốt cuộn); trang hiện tại tự tải lại, lựa chọn lưu vào
  `settings` (`desktop=0/1`) và áp dụng ngay từ lần điều hướng đầu khi mở app.
- Mượt mà: screencast JPEG 864×1680 quality 58 (UI phóng lên 1080×2100) thay
  vì stream full-res, giảm băng thông CDP và thời gian decode mỗi frame.
- Overlay: Tabs (mở/đóng/chuyển/khôi phục phiên), Bookmarks (mở/xoá),
  History (mở/xoá/xoá tất cả), Downloads (danh sách tệp đã tải + xoá),
  Settings (engine, theme, gợi ý, xoá lịch sử,
  cookie, cache, About, Dấu trang), About, Context (menu nhấn giữ).
- Tải xuống: `Page/Browser.setDownloadBehavior` trỏ về `/opt/state/Downloads`
  (`/opt/state` được bind vào chroot Chromium). Tệp hoàn tất được phát hiện
  bằng quét thư mục mỗi giây và hiện toast; danh sách trong menu "Tải xuống".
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
- Chưa có UI cho Downloads, PDF viewer, Passwords, Incognito, quyền theo
  site, Extensions, DevTools/developer mode.
- Nút Forward chưa có; Back dùng `history.back()`.
- Chưa đo benchmark hiệu năng (RAM/CPU/FPS) một cách chính thức.
- Video/DRM/codec chưa được kiểm chứng; bản Chromium Alpine có thể thiếu
  codec độc quyền.
- TLS do Chromium xác thực (không có bypass trong app); thời gian hệ thống
  phải đúng để cert hợp lệ.
- Trạng thái engine dựa trên CDP; nếu Chromium chết, app báo
  "Chromium đã dừng" và cho `retry` (debug) / nút thử lại ở màn splash khi
  lỗi boot.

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
