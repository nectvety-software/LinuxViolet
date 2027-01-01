# LEGACY_AUDIT — trình duyệt C hiện tại (`nova-browser-c`)

Ngày kiểm tra: 2027-01-01. Nguồn: đọc trực tiếp `tools/browser/` trong
LinuxViolet (12.709 dòng C ngoài vendor) và script build
`build/make_rootfs.sh`.

## 0. Tóm tắt

Trình duyệt dự phòng của LinuxViolet là **một port của Qeafbrowser v1.7**
(engine WML/HTML dạng dòng) + QuickJS-ng nhúng + front-end vẽ bằng `nova-ui`
(DRM dumb buffer, touch evdev). Nó **không có engine layout/CSS thực sự**, không
có mạng trong tiến trình: mọi trang đều tải bằng `system("wget ...")`.

- Binary: `/usr/bin/nova-browser-c` (~350 KB, static aarch64) — điểm tải chính
  là trang chủ + tìm kiếm, vẽ nội dung dạng dòng như trình đọc văn bản.
- Trình duyệt mặc định của máy **không phải** nó: NovaBrowser là app
  Gecko-based ở `/opt/apps/novabrowser` (Firefox/Xorg). `nova-browser-c` chỉ là
  fallback khi Gecko không chạy được.
- Không có Chromium/Blink/CEF/Electron/QtWebEngine ở bất kỳ đâu.

## 1. Bảng đối chiếu thành phần

| Thành phần hiện tại | Ngôn ngữ | Chức năng | Hạn chế | Cần thay bằng | Phương án Rust |
|---|---|---|---|---|---|
| `tools/browser/main.c` (3.791 dòng) | C11 | UI (nova-ui), thanh địa chỉ, tab, lịch sử, download, tìm kiếm, favicon, trang chủ, phím/touch, clipboard, voice | một file khổng lồ; toàn bộ state là biến `static`; vẽ trực tiếp framebuffer, không có tầng layout | `browser::{session,tab,navigation}` + `platform/ui` + `graphics` | Tách Rust: `session.rs` giữ state tab/lịch sử, `navigation.rs` URL/redirect, `platform/display.rs` gọi `nova-ui` qua FFI; UI VQE chuyển dần |
| `wml.c` (1.002 dòng) — engine Qeafbrowser v1.7 | C11 | Parser HTML/WML một lượt thành danh sách dòng chữ + link + ảnh (`struct Doc`), có đọc `<title>`, meta/OG/Twitter, favicon, RSS/WML; nhận diện (nhưng không thực thi) `svg`, `canvas`, `video`, `iframe`, `form`/`input`, bảng, `blockquote`, `pre`, `section` | Không có CSS/layout thực sự (không box model, flex, grid, media query); form/input không gửi được; canvas/video/svg không render; vẽ lệch theo `SCR_W` cố định 984 px nên không responsive | `engine::{html,css,dom,layout,rendering}` | HTML: `html5ever` (đã có trong cache cargo của máy). CSS: `cssparser` + cascade/selector tự viết. Layout: `taffy` (flex/grid). Render: rasterizer riêng + `ab_glyph` với font hiện có |
| `js.c` (2.915 dòng) + `vendor/quickjs.c` (QuickJS-ng) | C11 | DOM nhỏ trong JS: `document.*`, timers, events, `alert`, `location`, click link → tạo DOM rồi serialize lại HTML cho line renderer | **không** fetch/XHR, không localStorage, không canvas, không ES modules; không có CSP/sandbox; JS chạy trong cùng tiến trình UI (không cô lập) | `engine::javascript` + `security` | Giữ QuickJS (đã đóng gói trong repo, không cần mạng để lấy crate); bọc bằng FFI Rust `rquickjs`-style tự viết mỏng; bổ sung fetch/storage; cách ly bằng process riêng cho nội dung web |
| Tải trang: `system("wget ...")` rải rác `main.c` (dòng 909, 1544, 1694, 1943...) | C | HTTP/HTTPS + proxy dựa vào busybox wget và CA hệ thống | khởi tạo shell, không cache, không cookie jar, không redirect handling, không header, chặn cả tiến trình khi tải; timeout 5–20 s | `network::{http,https,cache,cookies}` | `reqwest` (rustls) + `hyper` + `tokio` — đều đã nằm trong cargo cache của máy (không cần crates.io cho lần build này); cookie jar tự viết hoặc `cookie_store` |
| Ảnh: `vendor/stb_image.h` qua `nsvg`/stb | C header | giải mã JPEG/PNG/BMP/GIF | chặn UI khi decode; không lazy-load; không giới hạn kích thước ảnh | `graphics::image` | `image` crate 0.25 (đã cache), decode ở thread nền, giới hạn pixel |
| Phím ảo: dùng `nova-kb` (chung với shell) | C | nhập URL/tìm kiếm | không autocomplete lịch sử | `platform/input` | dùng chung, không thay |
| `preview.c`/`test_wml.c`/`test_js.c` | C | test đơn giản (parse trang, chạy JS) | không phải test tự động thu thập kết quả | `tests/` | `cargo test` + test HTML/CSS/JS + integration tải trang thật |
| `icons_material.h` (4.315 dòng) | C | glyph icon Material cho UI | nhúng vào mã | `platform/icons` | giữ font icon, chuyển thành resource/nén |

## 2. Kế thừa từ Qeafbrowser v1.7

Từ `include/browser.h` (v1.7) trong repo cũ (`D:/Program/arduino/.../Qeafbrowser_v1.7`),
port sang NovaLinux giữ nguyên:

- `struct Doc` với `lines[MAX_LINES=8192]`, `links[MAX_LINKS=512]`,
  `images[MAX_IMAGES=128]`.
- Parser một lượt theo kiểu "đọc tag, gom chữ vào dòng".
- Khái niệm `is_wml` (WAP/WML), `doc_line_is_separator`, metadata favicon/OG.

Đã bỏ khỏi bản gốc: Arduino, `WString`, SD store, WiFi client của ESP.

## 3. API đang được launcher / QEAF runtime gọi

- Launcher: mở bằng tên app `browser` (`tools/launcher/launcher.c` dòng 1106,
  1990, 2124) → `nova-browser-c` khi app Gecko không có.
- Shell VQE: `nova-shell-vq.c` có mục Browser trong lưới app; khi chạy Gecko
  thì dùng `/opt/apps/novabrowser/nova-firefox` + Xorg.
- Không có API C ổn định nào cho phần bên ngoài: mọi thứ là một tiến trình
  standalone đọc `argv` và hình của nó. `browser.h`/`js.h` chỉ dùng nội bộ
  `main.c`.

Hệ quả: bản Rust có thể tự do định nghĩa lại API (xem `API.md`) mà không phải
giữ ABI cũ, miễn là giữ 3 điểm vào: mở URL từ launcher (`argv[1]`), trả cử chỉ
quay lại, và đăng ký tên app trong bảng app của shell.

## 4. Kiểm tra renderer WML/HTML

- Chuẩn hoá whitespace bằng tay, tách block khi gặp `p`, `div`, `h1`…`h6`,
  `li`, `tr`, `blockquote`, `pre`, `hr`.
- Có `table` (chỉ đọc ô), `form`/`input` (ghi thành ký tự `[_____]`), không có
  submit thật.
- CSS chỉ đọc được `<style>` để lấy màu nền chủ đạo (qua meta/theme-color),
  **không** áp dụng CSS.
- Không có khái niệm `box`, `margin`, `padding`, float, flex, grid.

## 5. Kiểm tra QuickJS

- Nhúng `quickjs.c`, `libregexp.c`, `libunicode.c`, `dtoa.c` (QuickJS-ng).
- `js.c` dựng DOM C trong Rust? không — bằng C: cây `Node` trong `js.c`, gắn
  thuộc tính JS riêng. Chạy `<script>` inline theo thứ tự tài liệu.
- Cái gì chạy được: timers (`setTimeout`), `document.querySelector`-ish,
  `innerHTML`, đổi style/attribute, `click`, `location`, `alert`.
- Cái gì **không**: `fetch`, `XMLHttpRequest`, `localStorage`, ES modules,
  `Promise` do host cung cấp (chỉ có Promise nội tại của QuickJS), canvas,
  worker, Media API.
- Vòng lặp JS nằm cùng thread UI (`js_tick()` mỗi frame), nên script nặng
  treo cả app.

## 6. Cơ chế tải trang

- URL được xử lý bởi `main.c` (chuẩn hoá scheme, `https://` mặc định).
- Tải bằng `system("wget -q -T 8 -t 1 -O '<file>' '<url>'")` (có biến thể
  proxy `http_proxy=`/`https_proxy=` lấy từ state Wi-Fi).
- Không xem status code, không theo header, không cookie, không cache,
  không user agent đầy đủ (UA cố định `Mozilla/5.0 (Linux; NovaLinux) …`).
- Không có tầng TLS riêng; dựa hoàn toàn vào busybox wget + CA bundle.

## 7. Quản lý bộ nhớ

- `Doc` cấp phát tĩnh rất lớn (`lines[8192]` × 24 byte ≈ 200 KB, links,
  images) nằm bên trong `malloc` của mỗi trang.
- `main.c` giữ buffer trang, ảnh decode, bitmap favicon theo `malloc`, không
  có giới hạn tổng; đóng tab không giải phóng triệt để (leak ảnh).
- Không có memory limit cho từng tab.

## 8. Script build & đóng gói

`build/make_rootfs.sh` dòng 422–437 biên dịch:

```
aarch64-linux-gnu-gcc-12 -static -Os -s \
  main.c wml.c js.c vendor/quickjs.c vendor/dtoa.c \
  vendor/libregexp.c vendor/libunicode.c  →  /usr/bin/nova-browser-c
```

Kèm `nova-ui`, `nova-kb`, `nova-clipboard`, `stb_image`; bản `preview` trên
host dùng `-DNOVA_HOST` (`tools/browser/preview.c`). Không có package riêng,
không có manifest xoá được — chỉ là một dòng trong `make_rootfs.sh`.

## 9. Hướng thay thế bằng Rust (ngắn)

1. **Browser core** (`browser/`): session, tab, history, downloads, permissions
   — độc lập, `cargo test` đầy đủ.
2. **Network** (`network/`): `reqwest` (rustls) + `tokio`; cookie jar, cache
   HTTP trong RAM/đĩa, redirect, proxy, kiểm tra chứng chỉ mặc định (không tắt).
3. **Engine** (`engine/`): `html5ever` → DOM, `cssparser` → cascade,
   `taffy` → layout, rasterizer riêng (`tiny-skia`-style hoặc tự viết) → buffer;
   JS = QuickJS nhúng của repo qua FFI mỏng.
4. **Platform** (`platform/`): gọi `nova-ui` C qua FFI (DRM/dumb
   buffer), touch từ evdev; fallback CPU render khi không có GPU.
5. **FFI/IPC** (`ffi/`): cổng C ổn định cho launcher/QEAF, không expose nội
   bộ engine.

Chi tiết lựa chọn engine nằm trong `ARCHITECTURE.md`.
