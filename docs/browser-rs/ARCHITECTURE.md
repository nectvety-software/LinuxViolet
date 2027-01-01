# Nova Browser Core — Kiến trúc

Ngày: 2027-01-01 · Crate: `tools/browser-rs` · Binary: `nova-browser`

## 1. Tổng quan

Nova Browser Core là lõi trình duyệt viết bằng Rust (stable, `edition = 2021`)
chạy native trên LinuxViolet (`aarch64-unknown-linux-gnu`). Nó **không** dùng
Chromium, Blink, CEF, Electron hay QtWebEngine; toàn bộ stack kéo từ crates.io.

Tách ba lớp rõ ràng:

```
┌──────────────────────────┐  UI (Nova shell / nova-ui / launcher)
├──────────────────────────┤  browser/   Session · Tab · navigation   ← không thấy engine
├──────────────────────────┤  network/   HTTP(S) reqwest+rustls · cookie · cache
├──────────────────────────┤  engine/    html · css · dom · layout · rendering · javascript
├──────────────────────────┤  graphics/  software rasterizer (tiny-skia)
├──────────────────────────┤  platform/  LinuxViolet display/input glue
├──────────────────────────┤  security/  origin, scheme, local-host policy
├──────────────────────────┤  storage/   history · bookmarks · downloads (plain files)
└──────────────────────────┘  ffi/       C ABI cho launcher & QEAF Runtime
```

## 2. Các module

| Module | File | Trạng thái thật |
|---|---|---|
| `browser::session` | `src/browser/session.rs` | Đang chạy: nhiều tab, tab hoạt động, mở/đóng/chọn tab |
| `browser::tab` | `src/browser/tab.rs` | Đang chạy: lịch sử back/forward, title, document |
| `browser::navigation` | `src/browser/navigation.rs` | Đang chạy: chuẩn hoá URL (thiếu scheme → `https://`, chuỗi tìm kiếm → DuckDuckGo) |
| `browser::loader` | `src/browser/loader.rs` | Đang chạy: tải `<link rel=stylesheet>` và `<script src>` (tối đa 24 tài nguyên, mỗi cái ≤ 2 MB) rồi chèn nội dung vào tài liệu để CSS cascade và QuickJS thấy được |
| `network::http` | `src/network/http.rs` | Đang chạy: reqwest 0.12 + rustls, TLS verify bật, timeout 20 s, connect 8 s, theo 8 redirect, cookie store bật, gzip/brotli/deflate, HTTP/2 |
| `network::cookies` | `src/network/cookies.rs` | Máy cookie tối giản theo host (name=value); chưa xử lý domain/path/expiry |
| `network::cache` | `src/network/cache.rs` | Cache trong bộ nhớ theo URL + TTL, eviction cũ nhất |
| `engine::html` | `src/engine/html.rs` | html5ever 0.27 (tokenizer + tree builder spec) → `markup5ever_rcdom`; `title()`, `text()` bỏ `<script>/<style>/<noscript>/<template>`; `Document::parse_page(bytes, url)` chạy script rồi ghép lại `<style>` (mini-DOM C không giữ `<style>`) |
| `engine::dom` | `src/engine/dom.rs` | Duyệt node, `attr`, `text_of`, `find_first`, `find_all` |
| `engine::css` | `src/engine/css.rs` | Parse khai báo (`color`, `background`, `font-size`, `font-weight`, `font-style`, `text-align`, `display`, màu #rgb/#rrggbb/tên cơ bản) + **stylesheet**: `parse_stylesheet` gom rule từ `<style>`, selector tag/`.class`/`#id`/`tag.class`/`*`, bỏ at-rule; `matched_style` xếp theo specificity rồi thứ tự nguồn |
| `engine::layout` | `src/engine/layout.rs` | Layout block: xếp hộp dọc, gom nội dung inline theo block, xuống dòng bằng metric font thật; thu `<style>` của trang, áp UA default (h1–h6, b/strong, small) → rule CSS → `style="…"`; bỏ cây con `script/style/noscript/template/head/title`; **chưa** dùng Taffy (flex/grid) |
| `engine::rendering` | `src/engine/rendering.rs` | Rasterize nền hộp + vẽ glyph chữ (ab_glyph, khử răng cưa) với màu/căn lề/font-size từ style, xuất PNG |
| `engine::javascript` | `src/engine/javascript.rs` + `build.rs` | **Đang chạy**: gọi C `js_page_load`/`js_page_serialize`/`js_page_close` từ `tools/browser/js.c` + `vendor/quickjs.c` (biên dịch bằng `cc` thành lib tĩnh `novaquickjs`); `run_page_scripts(html, url)` trả DOM sau khi script chạy; có `JS_LOCK` vì mini-DOM C chỉ có một document toàn cục |
| `graphics::text` | `src/graphics/text.rs` | Font DejaVu Sans/DejaVu Sans Bold nhúng sẵn (`assets/`): đo bề rộng, ngắt dòng, blit glyph có khử răng cưa vào pixmap |
| `graphics::software` | `src/graphics/software.rs` | Backend CPU: giữ frame RGBA cuối, dùng làm fallback |
| `security` | `src/security/mod.rs` | `origin`, `same_origin`, `is_navigable_scheme`, `is_local_host` |
| `storage` | `src/storage/mod.rs` | Lưu danh sách dòng (history/bookmarks) dưới thư mục state |
| `platform` | `src/platform/mod.rs` | Mới là khung, chưa có tích hợp nova-ui/evdev |
| `ffi` | `src/ffi/mod.rs` | Mới là khung, C ABI chưa hiện thực |

## 3. Luồng xử lý một trang (headless)

```
CLI: nova-browser [--text | --png out.png] <url>
  1. navigation::normalize(url)          → URL tuyệt đối
  2. network::http::Client::get(url)     → Response{url,status,content_type,body}
  3. Document::parse_page(body, url)      → QuickJS chạy script, DOM C serialize lại → parse RcDom
  4. Session/Tab.navigate(url) + set_document(doc)
  5. --text  → Document::text()
     --png   → layout::block_layout(doc, 1080, 24)
               rendering::rasterize(...) → PNG file
     mặc định→ in url/status/content-type/bytes/title
```

Trên thiết bị thật, bước 1–4 đã được kiểm chứng cho `https://example.com`
(xem `TEST_REPORT.md`). Bước hiển thị vào khung hình của shell thì chưa nối.

## 4. Vì sao không dùng WebKitGTK/Servo làm nền ngay?

- **WebKitGTK**: kéo GTK3 + X11/Wayland + nhiều thư viện hệ thống, trái yêu
  cầu "không mặc định WebKitGTK nếu kéo theo GTK/X11" và rất nặng cho rootfs
  Alpine/busybox trên Snapdragon 675.
- **Servo**: đúng hướng nhất (Rust, không Chromium) nhưng cần tín hiệu GPU
  hiện đại; kernel 4.14 của máy chỉ có KGSL, không có DRM/msm, nên render
  GL/WebRender phải fallback phần mềm, và thời gian build cross-compile rất cao.
- Vì vậy trước mắt là một engine độc lập, nhỏ, tự chủ từ `html5ever` +
  `tiny-skia`, giữ cửa để thay backend layout/render bằng Servo sau này.

## 5. Ràng buộc không đổi

- Không phụ thuộc Chromium/Blink/CEF/Electron/QtWebEngine (cả mã trực tiếp
  lẫn runtime kéo theo).
- Không bao giờ tắt kiểm tra chứng chỉ TLS.
- Không báo "hỗ trợ HTML5/CSS3 đầy đủ" khi chưa có kiểm thử thật.
- `tools/browser/` và `/usr/bin/nova-browser-c` giữ nguyên đến khi bản Rust
  vượt kiểm thử chấp nhận trên máy.
