# Nova Browser Core — API

Ngày: 2027-01-01 · Crate `nova_browser` (v0.1.0)

Tài liệu này chỉ liệt kê những API **đã hiện thực và chạy được** trong
`tools/browser-rs/src`. Phần mới có khung (chưa chạy) được ghi rõ ở §5.

## 1. CLI

```
nova-browser <url>                     # tóm tắt: status, url, content-type, bytes, title, trích text
nova-browser --text <url>              # in toàn bộ text hiển thị
nova-browser --png <url> <out.png>     # rasterize (1080px rộng) ra PNG
nova-browser [--text|--png out.png] /duong/dan/trang.html
```

`<url>` có thể là `http(s)://…`, hoặc một đường dẫn tệp / `file://…` để mở
trang cục bộ (không qua mạng).

Đầu ra tóm tắt:

```
status: 200
url: https://example.com/
content-type: text/html; charset=utf-8
bytes: 577
title: Example Domain
text: 342 chars
```

Mã thoát: `0` thành công, `1` lỗi mạng/HTTP/ghi file, `2` sai cú pháp.

## 2. Rust API

### `browser`

```rust
use nova_browser::browser::Session;

let mut s = Session::new();                 // sẵn 1 tab
let idx = s.open_tab(Some("https://a/"));   // -> usize
s.select_tab(idx);
s.close_tab(idx);
s.active_tab();           // &Tab
s.active_tab_mut();       // &mut Tab
```

`Tab`:

```rust
tab.navigate("https://a/");       // cắt nhánh forward, thêm entry
tab.url()                          // Option<&str>
tab.can_go_back() / can_go_forward()
tab.back() / tab.forward()         // Option<&str>
tab.set_document(doc);             // cập nhật title + document
tab.title                           // String
```

`navigation::normalize(input) -> String`: `example.com` → `https://example.com`;
câu tìm kiếm → `https://duckduckgo.com/?q=…`.

### `engine::javascript`

```rust
use nova_browser::engine::javascript::run_page_scripts;

if let Some(page) = run_page_scripts(html, "https://example.com/") {
    let mutated_html = page.html;   // DOM sau khi script chạy
}
```

Trả `None` khi trang không có `<script` hoặc runtime không khởi động được.
`Document::parse_page(bytes, url)` gọi hàm này rồi parse lại HTML kết quả và
ghép lại các khối `<style>` gốc (mini-DOM C bỏ chúng). Hai callback
`js_host_log` / `js_host_alert` được export `#[no_mangle]` để C gọi lại (in ra
stderr).

### `browser::loader`

```rust
use nova_browser::browser::loader;

let html = loader::inline_subresources(&client, &page_text, &page_url).await;
```

Nội tuyến hoá stylesheet ngoài thành `<style>…</style>` và script ngoài thành
`<script>…</script>` (tối đa 24 tài nguyên, mỗi tài nguyên ≤ 2 MB, chỉ
http/https, URL tương đối giải theo địa chỉ trang). Tải lỗi thì giữ nguyên thẻ.

### `network::http`

```rust
use nova_browser::network::http::Client;

let client = Client::new()?;                // HttpError nếu builder lỗi
let resp = client.get("https://example.com/").await?;
resp.status;        // u16
resp.url;           // Url cuối cùng sau redirect
resp.content_type;  // Option<String>
resp.body;          // Vec<u8>
resp.text();        // String (UTF-8 lossy)
resp.is_ok();       // 200..=399
```

`HttpError::{InvalidUrl(String), Request(String)}` — `Display + Error`.
Chỉ cho `http`/`https`; scheme khác bị từ chối.

### `network::cookies` / `network::cache`

```rust
jar.set_from_header("example.com", "sid=abc; Path=/; HttpOnly");
jar.header_for("example.com");   // Some("sid=abc")
jar.get("example.com", "sid");   // Some("abc")
jar.clear();

let mut c = Cache::new(64);
c.get(url);                       // Option<&Response> (theo TTL)
c.put(url.into(), resp, Duration::from_secs(60));
c.clear();
```

### `engine`

```rust
use nova_browser::engine::{html::Document, layout, rendering};

let doc = Document::parse(body_bytes);
doc.title();   // Option<String>
doc.text();    // String — bỏ script/style/noscript/template
doc.dom;       // markup5ever_rcdom::RcDom

let l = layout::block_layout(&doc, 1080.0, 24.0);   // Layout { items, width, height }
let frame = rendering::rasterize(&l, 1080, 1200, [255,255,255,255]);
let png: Vec<u8> = frame.png()?;                    // Err(String)
frame.rgba();                                       // &[u8]
```

`engine::css::parse_declarations("color:#f00;font-size:20px") -> Style` với
`Style { color, background, font_size_px, bold, italic, text_align, display }`
và `parse_color("#abc") -> Option<[u8;4]>`.

`engine::dom`: `tag_name`, `attr`, `text_of`, `find_first`, `find_all`.

### `security`

```rust
origin(&Url) -> String;             // scheme://host:port
same_origin(&a, &b) -> bool;
is_navigable_scheme(&url) -> bool;  // http | https | about | file
is_local_host(&url) -> bool;        // localhost | 127.0.0.1 | ::1 | 192.168.*
```

### `storage`

```rust
let store = Store::new("/opt/state/browser")?;
store.load_list("history")?;         // Vec<String>
store.save_list("bookmarks", &items)?;
```

## 3. Bảo đảm bảo mật đang có

- TLS luôn xác minh qua bộ chứng chỉ của rustls; không có cờ tắt verify.
- URL scheme bị giới hạn (`http`/`https`).
- Trang từ xa không được tự gọi vào mạng LAN/loopback: `is_local_host` cung
  cấp predicate; **chính sách áp dụng** cho tầng tải mới chỉ có ở mức gọi ý,
  sẽ nối vào `Client::get` khi phần subresource/iframe ra đời.
- Cookie hiện lưu theo host cục bộ của tiến trình, không ghi đĩa.

## 4. Giới hạn đã biết của API hiện tại

- Rasterizer vẽ nền hộp + chữ; **chưa** có ảnh, viền, bo góc.
- Layout là một cột block; không flex/grid/bảng/float.
- Không có mạng subresource: ảnh, CSS ngoài, font ngoài và `<script src>` đều
  chưa tải (C in `[js] external <script src> is not supported`).
- Mini-DOM của C chỉ có một document toàn cục: không chạy song song nhiều trang.

## 4b. C ABI (`src/ffi/mod.rs`, thư viện `libnova_browser.a`)

Crate build thêm `staticlib` để shell/launcher C link trực tiếp:

```c
unsigned char *nova_browser_render(const char *url, int width,
                                   int *out_w, int *out_h,
                                   char *title, int title_cap);
void  nova_browser_free(unsigned char *ptr, size_t len);   // len = w*h*4
const char *nova_browser_version(void);
```

`nova_browser_render` chạy đồng bộ: tải trang → nội tuyến CSS/script → chạy
QuickJS → layout → rasterize, trả buffer RGBA (mặc định nền trắng), `w` kẹp
320..4096, `h` kẹp 256..20000. Trả `NULL` khi lỗi. `title` nhận bản UTF-8
kết thúc NUL (nếu truyền). Cần link thêm `-lpthread -ldl -lm`.

Đã kiểm chứng bằng chương trình C thật trên máy (xem `TEST_REPORT.md` §2.9).

## 5. Khung chưa hiện thực (không được coi là API khả dụng)

| Module | Nội dung | Trạng thái |
|---|---|---|
| (đã thay) | `JsContext` cũ bị xoá, thay bằng `run_page_scripts` chạy QuickJS thật | Supported |
| `ffi` | C ABI cho launcher/QEAF Runtime | **đã có** `nova_browser_render/free/version` (xem §4b) |
| `platform` | display/input LinuxViolet | khung, rỗng — máy không có `/dev/fb0`, hiển thị phải qua nova-ui/KMS trong shell |
