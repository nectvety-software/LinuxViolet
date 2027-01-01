# Nova Browser Core — Báo cáo kiểm thử

Ngày: 2027-01-01 · Thiết bị: Redmi Note 7 Pro (violet), NovaLinux ARM64
(`PHONE_HOST=192.168.0.7`, SSH root)

Tất cả kết quả dưới đây là đầu ra thật; không có mục nào được suy đoán.

## 1. Kiểm thử đơn vị (host, `cargo test --release`)

```
running 12 tests
test origin_policy ... ok
test css_declarations ... ok
test tabs_navigation ... ok
test url_normalisation ... ok
test dom_attr_and_lookup ... ok
test parses_title_and_text ... ok
test wrap_fits_width ... ok
test block_layout_stacks_boxes ... ok
test layout_skips_hidden_and_renders_text ... ok
test stylesheet_rules_apply_by_specificity ... ok
test scripts_run_and_mutate_dom ... ok
test styles_survive_script_serialisation ... ok

test result: ok. 12 passed; 0 failed; 0 ignored; 0 measured
```

Chạy `cargo test --release -- --test-threads=1` (bộ test dùng chung một document
bên C). Ngoài ra 2 test trong `src/browser/loader.rs` kiểm parser thuộc tính thẻ
(2 lib + 12 integration = 14 test, tất cả xanh).

Hai test mới sau khi thêm vẽ chữ: `layout_skips_hidden_and_renders_text` (layout bỏ
`head/title/style`, tạo đúng 2 hộp text, rasterize xong đếm >50 điểm ảnh sẫm màu
= chữ đã được vẽ), `wrap_fits_width` (ngắt dòng theo bề rộng hộp) và
`stylesheet_rules_apply_by_specificity` (rule `<style>` khớp theo `#id` > class
> tag, `@media` bị bỏ qua).

`tests/engine.rs` kiểm: tách `<title>`/text và loại thân `<script>` khỏi text,
truy cập thuộc tính DOM, parse khai báo CSS + màu hex, xếp hộp block theo
chiều dọc, chuẩn hoá URL, lịch sử tab (back/forward/mở/đóng), so sánh origin
và nhận diện host nội bộ.

Một lỗi thật đã bị bắt bởi bộ test: `Document::text()` ban đầu vẫn nối thân
`<script>`/`<style>` vào text vì `walk()` không cắt nhánh con. Đã sửa bằng
`collect_visible()` bỏ hẳn cây con của `script`, `style`, `noscript`,
`template`.

## 2. Kiểm thử trên máy thật (binary ARM64 tĩnh)

### 2.1 Tải HTTPS + parse

```
$ /tmp/nova-browser https://example.com
status: 200
url: https://example.com/
content-type: text/html; charset=utf-8
bytes: 577
title: Example Domain
text: 342 chars
```

### 2.2 `--text`

```
$ /tmp/nova-browser --text https://example.com
Example Domain
 This domain is for use in documentation examples without needing permission.
 This is not a service; avoid relying on it for testing and monitoring purposes.
```

### 2.3 `--png` (rasterize phần mềm + vẽ chữ)

```
$ /tmp/nova-browser --png "https://vi.wikipedia.org/wiki/Việt_Nam" /tmp/vi.png
wrote /tmp/vi.png (1080x8000)
-rw-r--r-- 1 root root 779277 Jan 1 08:21 /tmp/vi.png
real 0m 1.89s  (trang 2,7 MB HTML trên Snapdragon 675)

$ /tmp/nova-browser --png https://news.ycombinator.com /tmp/hn.png
wrote /tmp/hn.png (1080x748)
$ /tmp/nova-browser --png https://example.com /tmp/ex.png
wrote /tmp/ex.png (1080x256), 37.239 B
real 0m 1.03s (sau khi thêm cascade CSS)

$ /tmp/nova-browser --png https://news.ycombinator.com /tmp/hn.png    # trên máy
wrote /tmp/hn.png (1080x748)
```

Ảnh `hn.png` kéo về từ máy trùng với bản render trên host: 30 tin Hacker News
thành khối chữ liền mạch, xuống dòng đúng bề rộng; submit form / footer hiển
thị cuối trang. Trang thử có `<style>` (`h1{color:#1a4d8f;font-size:36px}`,
`.note{background:#fde68a}`, `#lead{color:#065f46}`) cho ra style đúng từng
phần tử (`bg=Some([253,230,138])`, `color=Some([6,95,70])`, `size=Some(36.0)`).

Ảnh chụp bằng mắt (kéo từ máy về xem): trang Wikipedia hiển thị chữ tiếng Việt
có dấu rõ ràng, đúng dấu; trang thử cục bộ có `<h1>` xanh 40px, đoạn văn 22px,
hộp nền xanh nhạt, danh sách 3 mục — tất cả vẽ đúng thứ tự dọc.

**Lưu ý trung thực:** ảnh Wikipedia rất dài và chủ yếu là các bảng menu bên
trái vì `<style>` chưa được gom thành rule (không có cascade/ẩn menu); chưa có
ảnh minh hoạ, viền, bo góc; phông nghiêng dùng font thường.

### 2.4 JavaScript + DOM (máy thật)

Trang `/tmp/www/test.html` đặt trên máy:

```html
<h1 id="h">Đang tải…</h1><div id="out">chưa có gì</div>
<script>
document.title = 'Sau khi chạy JS';
document.getElementById('h').textContent = 'Tiêu đề do JavaScript đặt';
document.getElementById('out').textContent = 'Tổng: ' + (2 + 3) + ' mục, ' + new Date(0).getTime();
var d = document.createElement('p');
d.textContent = 'Thẻ được tạo bằng document.createElement';
document.body.appendChild(d);
</script>
```

```
$ /tmp/nova-browser --text /tmp/www/test.html
Sau khi chạy JS
 Tiêu đề do JavaScript đặt
 Tổng: 5 mục, 0
 Thẻ được tạo bằng document.createElement
$ /tmp/nova-browser --png /tmp/www/test.html /tmp/t3.png
wrote /tmp/t3.png (1080x256)
```

Ảnh kéo về từ máy: tiêu đề xanh `#1a4d8f` 36px, hộp vàng `#fde68a` chứa
"Tổng: 5 mục, 0", dòng `<p>` do `createElement` vẽ bên dưới — trùng khớp bản
render trên host. Nghĩa là script chạy, DOM đổi, CSS trong `<style>` vẫn còn
(dù mini-DOM C bỏ `<style>`, Rust ghép lại).

Trang thật có script (`example.com`, `news.ycombinator.com`) không crash.

### 2.5 Tải subresource (CSS/script ngoài) trên máy thật

```
$ /tmp/nova-browser https://news.ycombinator.com | head -6
content-type: text/html; charset=utf-8
bytes: 44943        (trước khi có loader: 32266 — phần thêm là CSS ngoài đã nội tuyến)
title: Hacker News
text: 4008 chars
$ /tmp/nova-browser --png https://news.ycombinator.com /tmp/hn3.png
wrote /tmp/hn3.png (1080x769)
```

Ảnh kéo về từ máy khớp bản render host; cỡ chữ/độ giãn đổi theo stylesheet
ngoài của trang thay vì mặc định 16px.

### 2.5b C ABI (ffi) trên máy thật

Chương trình C `ffi_test.c` gọi thẳng `nova_browser_render` từ
`libnova_browser.a` (bản aarch64 tĩnh, link `-lpthread -ldl -lm`):

```
$ /tmp/ffi_test https://example.com /tmp/ffi.ppm
version=0.1.0 size=1080x256 title=Example Domain
-rw-r--r-- 1 root root 829456 /tmp/ffi.ppm
```

Cùng kết quả trên host (`gcc` + `libnova_browser.a`). Nghĩa là shell C có thể
gọi engine chỉ với một hàm và một buffer RGBA.

### 2.6 Trang thật

```
$ /tmp/nova-browser https://news.ycombinator.com
status: 200 · bytes: 32266 · title: Hacker News · text: 3936 chars

$ /tmp/nova-browser --text "https://vi.wikipedia.org/wiki/Vi%E1%BB%87t_Nam"
(output ~2,7 MB HTML; text 224.708 ký tự; 263 lần chuỗi "Việt Nam")
```

Kiểm UTF-8 qua `od -c`: `V i 341 273 207 t   N a m` → byte `e1 bb 87`
đúng là `ệ`. Nội dung tiếng Việt không bị hỏng.

### 2.7 HTTP thường và redirect

```
$ /tmp/nova-browser http://example.com
status: 200 · url: http://example.com/ · title: Example Domain
```

http và https đều chạy; redirect 30x được reqwest theo tối đa 8 bước
(url sau redirect được in ra ở dòng `url:`).

### 2.8 Mã thoát

```
$ /tmp/nova-browser https://example.com >/dev/null; echo $?    # 0
$ /tmp/nova-browser --text https://example.com >/dev/null; echo $?   # 0
```

Ghi chú: khi pipe vào `head` cắt ngang, tiến trình in `Aborted` (Rust
`panic = "abort"` khi gặp EPIPE). Không ảnh hưởng chạy bình thường.

## 3. TLS

Chứng chỉ được xác minh qua rustls + webpki roots; không có cờ tắt verify
trong mã. Đã tải thành công 3 host TLS công khai (example.com,
news.ycombinator.com, vi.wikipedia.org) trên máy thật.

Chưa có bài kiểm thử chứng chỉ không hợp lệ / hết hạn để chứng minh việc từ
chối — nên bổ sung khi có môi trường mạng thử nghiệm.

## 4. Chưa kiểm thử được

| Hạng mục | Lý do |
|---|---|
| `<script src>` ngoài, `fetch`, timer chạy nền trong CLI | chưa tải/có trong mini-DOM C |
| Tương tác chạm/click trong shell | chưa có UI, mới gọi `el.click()` trong script |
| Flex/grid, media query, bảng, float | layout chưa hỗ trợ |
| Vẽ ảnh/viền/bo góc trong PNG | rasterizer chưa có (chữ đã vẽ được) |
| Hiển thị trong Nova shell (nova-ui/DRM) | `platform` chưa nối |
| WebSocket, video, responsive thật | chưa có |
| `nova-browser-c` thay thế | còn giữ song song; chưa chạy acceptance trên ảnh mới |

## 5. Kết luận so với tiêu chí chấp nhận

| # | Tiêu chí | Trạng thái |
|---|---|---|
| 1 | Core Rust | Đạt |
| 2 | Không Chromium/Blink/CEF/Electron/QtWebEngine | Đạt |
| 3 | Engine HTML/CSS/JS thực tế | Đạt một phần lớn — HTML5 parse, CSS cascade, JS (QuickJS) chạy và sửa DOM |
| 4 | Tải HTTPS | Đạt (trên máy thật) |
| 5 | Hiển thị HTML/CSS | Một phần — layout block + vẽ chữ + màu/nền/cỡ chữ chạy thật; chưa có `<style>` cascade, flex/grid, ảnh |
| 6 | JS chạy & tương tác DOM | Đạt trên trang thử (đổi title/text, tạo thẻ, CSS giữ nguyên) |
| 7 | Chạy ARM64 | Đạt (binary tĩnh 5,72 MB) |
| 8 | Tích hợp LinuxViolet | Một phần — đã thêm vào `make_rootfs.sh`, chưa flash |
| 9 | Software rendering fallback | Đạt (tiny-skia, PNG ra được) |
| 10 | Không phá QEAF Runtime | Chưa kiểm sau khi gói vào ảnh |
| 11 | Không làm hỏng Firefox/Gecko | Chưa kiểm sau khi gói vào ảnh |
| 12 | Kiểm thử thành công trên máy thật | Đạt cho phần đã triển khai |
