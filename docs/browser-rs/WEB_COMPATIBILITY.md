# Nova Browser Core — Độ tương thích web

Ngày: 2027-01-01 · Trạng thái crate v0.1.0

Phân loại: **Supported** = đã hiện thực và có kiểm thử; **Partial** = hiện
thực một phần, biết rõ giới hạn; **Planned** = chưa có mã; **Unsupported** =
không nằm trong kế hoạch gần.

## HTML

| Tính năng | Trạng thái | Ghi chú |
|---|---|---|
| Tokenizer + tree builder theo spec | Supported | `html5ever` 0.27, kể cả sửa lỗi cây chuẩn |
| `<title>` | Supported | có test |
| Trích text hiển thị | Supported | bỏ `script/style/noscript/template`; có test |
| Thuộc tính/thẻ tra cứu | Supported | `find_first`, `find_all`, `attr` |
| Form, bảng ngữ nghĩa | Partial | DOM có, layout chưa đặc thù |
| `<template>`, Shadow DOM | Planned | |
| Custom elements | Planned | |

## CSS

| Tính năng | Trạng thái | Ghi chú |
|---|---|---|
| Khai báo inline `style=""` | Supported | có test |
| `color`, `background`/`background-color` (hex, tên cơ bản) | Supported | có test |
| `font-size`, `font-weight`, `font-style`, `text-align`, `display` | Supported | có test |
| Khối `<style>`, selector tag/`.class`/`#id`/`tag.class`/`*`, specificity | Supported | `parse_stylesheet` sinh rule; `matched_style` xếp theo (specificity, thứ tự); có test `stylesheet_rules_apply_by_specificity` |
| `@media`, `@import`, at-rule khác | Unsupported hiện tại | bị bỏ qua khi parse (có test) |
| Selector hậu duệ/con (chỉ lấy phần tử cuối) | Partial | `div p` được hiểu như `p` |
| Style cho phần tử inline (`<b>`, `<a>` bên trong đoạn) | Planned | chữ của cả đoạn lấy style của khối cha |
| UA default stylesheet (h1–h6, b/strong, small) | Supported | bảng nhỏ trong `layout::ua_style` |
| Kế thừa, specificity, `!important` | Planned | |
| Flexbox / Grid (Taffy) | Planned | `taffy` đã khai báo nhưng chưa dùng (cargo cảnh báo) |
| Media query / responsive | Planned | |
| Bảng, float, position: absolute/fixed | Planned | |
| Font chữ ngoài, `@font-face`, biến CSS, animation | Planned | |
| `<link rel=stylesheet href=…>` ngoài | Supported | `browser::loader` tải CSS rồi chèn `<style>` |
| `@import`, shorthands phức tạp như `font:` | Unsupported hiện tại | |

## Layout & render

| Tính năng | Trạng thái | Ghi chú |
|---|---|---|
| Xếp block theo cột | Supported | `layout::block_layout`, có test |
| Ước lượng chiều cao text | Partial | dựa trên số ký tự / font-size |
| Vẽ nền hộp | Supported | `tiny-skia`, PNG hợp lệ trên máy thật |
| Vẽ glyph chữ (kể cả tiếng Việt có dấu) | Supported | ab_glyph + DejaVu Sans nhúng; có test `layout_skips_hidden_and_renders_text`, có ảnh render thật trên máy |
| Căn trái/giữa/phải, `font-size`, `font-weight:bold`, màu chữ | Supported | theo style từng hộp |
| Chữ nghiêng (`italic`) | Partial | style đã parse nhưng chưa có mặt chữ italic nhúng |
| Vẽ ảnh, viền, bo góc, bóng | Planned | `<img>` chưa tải và chưa vẽ; `stb_image`/`image` chưa nối |
| Backend GPU | Planned | máy chỉ có KGSL; fallback CPU là đường chính |
| Xuống dòng theo bề rộng hộp | Supported | `fonts().wrap`, có test `wrap_fits_width` |
| Cuộn trang, viewport tương tác | Planned | |

## JavaScript

| Tính năng | Trạng thái | Ghi chú |
|---|---|---|
| Thực thi `<script>` inline | Supported | QuickJS-ng trong `tools/browser/vendor` qua `js.c` (build.rs → lib `novaquickjs`); test `scripts_run_and_mutate_dom` xanh, chạy thật trên máy |
| `document.title` (đọc/ghi) | Supported | gán xong `doc.title()` đổi theo — có test |
| `document.getElementById` / `querySelector`(tag, class, id) | Supported | theo mini-DOM của `js.c` |
| `textContent`, `innerHTML` (đọc/ghi) | Supported | |
| `createElement`, `appendChild`, `removeChild`, `setAttribute`/`getAttribute` | Supported | test dùng `createElement` + `appendChild` |
| Sự kiện (`addEventListener`, `onclick`, `el.click()`) | Supported | mini-DOM C có bảng listener và dispatch |
| `setTimeout` / `setInterval` | Partial | có trong `js.c` nhưng host headless chưa bơm `js_tick()` nên timer chưa chạy trong CLI |
| `alert()` / `console.log` | Supported | in ra stderr (`js_host_alert`, `js_host_log`) |
| `location.href` (điều hướng từ script) | Partial | C có `js_take_nav()`, Rust chưa gọi |
| `<script src="…">` (script ngoài) | Supported | `browser::loader` tải rồi nội tuyến hoá trước khi QuickJS chạy |
| `fetch` / XHR / WebSocket | Unsupported hiện tại | mini-DOM C không có |
| localStorage / sessionStorage / IndexedDB | Unsupported hiện tại | |
| ES2020+ (theo QuickJS-ng) | Supported | phụ thuộc bản QuickJS-ng trong repo |

Một document JS mỗi lần (global state của C), có `Mutex` bảo vệ; bộ test chạy
`--test-threads=1` vì lý do đó.

## Mạng & bảo mật

| Tính năng | Trạng thái | Ghi chú |
|---|---|---|
| HTTP/1.1 & HTTP/2, TLS 1.2/1.3 (rustls) | Supported | tải thật 3 host HTTPS |
| Redirect (tối đa 8) | Supported | |
| gzip/brotli/deflate, charset UTF-8 | Supported | kiểm tiếng Việt trên máy thật |
| Cookie (trong bộ nhớ, theo host) | Partial | bỏ qua domain/path/expiry |
| Cache HTTP (RAM + TTL) | Partial | chưa theo `Cache-Control`/`ETag` |
| Same-origin policy | Partial | có hàm `same_origin`; chưa áp cho subresource |
| CSP, sandbox iframe, CORS | Planned | |
| Chặn trang từ xa quét LAN | Partial | có `is_local_host`, chưa cưỡng chế ở `Client::get` |
| Chế độ riêng tư | Planned | |
| TLS verify | Luôn bật | không có cờ tắt |

## Đa phương tiện

Video, audio, WebRTC, WebGL, PDF: **Unsupported** trong bản này. Máy không
có GPU DRM (chỉ KGSL) nên WebGL/GPU decode không phải mục tiêu trước mắt.

## Đánh giá các engine thay thế

| Phương án | Ưu | Nhược | Quyết định |
|---|---|---|---|
| Servo | Rust, không Chromium, chuẩn web cao | Cross-compile ARM64 rất nặng; cần GPU/GLES; boot lâu trên Snapdragon 675 | Để cửa sau: giữ trait layout/render để thay backend |
| WebKitGTK | Hỗ trợ web tốt | Kéo GTK3 + X11/Wayland + fontconfig/pango; trái yêu cầu; phình rootfs | Không dùng làm nền |
| Engine độc lập hiện tại (html5ever + tiny-skia) | Nhẹ, tĩnh 5,7 MB, chạy thật trên máy | Độ phủ web thấp, phải tự viết nhiều | Đang dùng |

## Cách đo độ phủ về sau

1. Bộ trang mẫu cục bộ trong `tests/` (HTML/CSS/JS cơ bản → nâng dần) và chạy
   `--text`/`--png` so sánh ảnh chụp mong đợi.
2. Danh sách trang thật (example.com, news.ycombinator.com, wikipedia) đo
   thủ công: byte nhận, title, text, số hộp layout.
3. Chỉ chuyển một mục từ Planned sang Supported khi có test hoặc log chạy thật.
