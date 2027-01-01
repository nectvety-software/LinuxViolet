# Nova Browser Core — Kế hoạch chuyển đổi khỏi `nova-browser-c`

Ngày: 2027-01-01

## 1. Hiện trạng

| Thành phần | Vị trí | Vai trò |
|---|---|---|
| NovaBrowser mặc định | `/opt/apps/novabrowser` (Gecko/Firefox, Xorg) | Trình duyệt chính của máy — **không đụng** |
| `nova-browser-c` | `tools/browser/` → ảnh `/usr/bin/nova-browser-c` | Port Qeafbrowser v1.7 (C, QuickJS, `system("wget …")`) — fallback |
| `nova-browser` (Rust) | `tools/browser-rs/` → ảnh `/usr/bin/nova-browser` | Core mới, hiện là CLI headless |

`tools/browser/` và binary `nova-browser-c` **giữ nguyên** cho đến khi bản
Rust vượt toàn bộ kiểm thử chấp nhận (mục 4).

## 2. Khác biệt hành vi cần biết khi chuyển

| Việc | `nova-browser-c` | `nova-browser` (Rust) |
|---|---|---|
| Tải mạng | `system("wget …")` mỗi lần | reqwest + rustls async, TLS verify, redirect 8, cookie store |
| Parse HTML | dạng dòng (`wml.c`) | html5ever (cây DOM theo spec) |
| Hiển thị | nova-ui fbdev | rasterize tiny-skia ra RGBA/PNG; chưa nối shell |
| CSS | rất hạn chế | inline declarations + màu/font-size/align/display |
| JS | QuickJS chạy được | chưa nối (`eval` → Err) |
| Ảnh | `stb_image` | chưa có |
| WML/WAP | có (di sản) | không có (không cần cho web hiện đại) |
| Kích thước | ~vài trăm KB tĩnh | 5,72 MB tĩnh |

Điểm yếu hiện tại của bản Rust so với bản C: chưa có JS, chưa vẽ chữ, chưa
có UI. Vì vậy **không** đổi binary mặc định ngay.

## 3. Lộ trình

| Bước | Nội dung | Điều kiện xong |
|---|---|---|
| 0 | Core + network + parse + layout + rasterize (đã xong một phần) | Test đơn vị xanh, HTTPS trên máy thật |
| 1 | Vẽ glyph chữ (font bundle) + ảnh | Ảnh `--png` của example.com có chữ đọc được |
| 2 | Nối QuickJS-ng (FFI) + DOM API tối thiểu | Script đổi `document.title`/text chạy được trên máy |
| 3 | Tầng `platform`: trình bày lên nova-ui, cuộn, chạm, thanh địa chỉ | Mở được trang trong shell bằng cảm ứng |
| 4 | C ABI `ffi` cho launcher + QEAF Runtime | Launcher gọi `nova_browser_open(url)` |
| 5 | Bảo mật: chặn LAN cho nội dung từ xa, CSP, cookie theo domain | Test bảo mật xanh |
| 6 | Song song: cài `nova-browser` vào ảnh, `nova-browser-c` giữ nguyên | Ảnh flash, QEAF + Firefox vẫn chạy |
| 7 | Đổi launcher sang `nova-browser` khi nhánh fallback được chọn | Kiểm thử chấp nhận mục 4 đạt |
| 8 | Xoá `nova-browser-c` và `tools/browser/` | Sau khi đã qua bước 7 |

## 4. Điều kiện để bỏ `nova-browser-c`

- Mở được ≥ 10 trang HTTPS thật, có chữ hiển thị đọc được.
- JavaScript chạy và tương tác DOM (đổi text, sự kiện `click`).
- Chạy ổn định trên máy thật (không crash trong phiên 10 phút).
- Không làm hỏng QEAF Runtime và app Firefox/Gecko ở `/opt/apps/novabrowser`.
- Có báo cáo kiểm thử thật trong `docs/browser-rs/TEST_REPORT.md`.

Cho tới lúc đó `build/make_rootfs.sh` cài **cả hai** binary; gói `nova-browser`
chỉ là thêm mới, không thay thế.

## 5. Rủi ro

- **Dung lượng**: binary tĩnh 5,7 MB thêm vào rootfs; chấp nhận được.
- **TLS**: rootfs có bộ CA? reqwest dùng webpki roots nhúng sẵn — đã tải
  HTTPS thành công trên máy nên không phụ thuộc `/etc/ssl` của thiết bị.
- **glibc tĩnh**: phải giữ `-C target-feature=+crt-static`; bản động
  (4,8 MB) sẽ không chạy trên rootfs musl.
- **Không có mạng khi build**: cần cache cargo có đủ crate hoặc build sẵn
  binary rồi để trong repo (chưa commit).
