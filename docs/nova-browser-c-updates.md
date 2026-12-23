# nova-browser-c — tài liệu cập nhật ứng dụng trình duyệt

> **Đã gỡ khỏi OS (2026-12-23):** app C này không còn được build và không có
> trong ảnh; trình duyệt duy nhất là Firefox (Gecko) ở
> `/opt/apps/org.mozilla.firefox`. Tài liệu giữ lại để tham khảo lịch sử, mã
> nguồn vẫn ở `tools/browser/` nhưng không được biên dịch.

Tài liệu này gom các thay đổi gần đây của **trình duyệt dự phòng C**
(`tools/browser/main.c`, binary `nova-browser-c`). Trình duyệt mặc định
của OS là NovaBrowser (Firefox ESR/Gecko, xem
[gecko-phase0-report.md](gecko-phase0-report.md)); trình duyệt Rust dùng
Chromium trước đây đã được gỡ bỏ khỏi OS. Mọi thay đổi dưới đây chỉ đụng
tới app C, không sửa engine, giao thức hay phân vùng máy.

## 1. Tổng quan thay đổi

| Nhóm | Nội dung | File chính |
|---|---|---|
| Menu nhấn giữ | Ảnh → **Tải hình ảnh**; liên kết → 5 thao tác thẻ + sao chép liên kết; văn bản → **Sao chép**, **Tìm kiếm bằng Google** | `main.c` |
| Giao diện | Chrome-like gọn: toolbar 48 dp, nav 52 dp, menu 44 dp/hàng, icon Material Icons đồng bộ | `main.c`, `icons_material.h` |
| Metadata web | Parse favicon, description, `og:title`, `og:image`, `theme-color`; chọn icon kiểu Chrome, decode ICO, fallback origin, lưu icon theo thẻ | `browser.h`, `wml.c`, `main.c` |
| Copy/paste | Clipboard dùng chung `/opt/state/clipboard`; Copy URL, Copy link/text, Paste vào thanh địa chỉ | `main.c` |

Tất cả tính năng cũ vẫn giữ: Start page (search/chips/shortcut/recent), tab,
bookmark, history, cache, VPN, gesture, back/forward/reload, context menu.

## 2. Hành vi tương tác

### 2.1 Nhấn giữ trên trang

Hit-test dùng chung `line_at()`, `image_at()`, `link_at()`, `word_at()` với
geometry lúc vẽ, nên menu chỉ mở đúng đối tượng dưới ngón tay.

| Đối tượng | Các mục menu |
|---|---|
| Ảnh inline (đã decode) | Tải hình ảnh |
| Liên kết `<a>` | Mở trong thẻ mới (nền) · Mở trong nhóm thẻ mới · Mở trong thẻ mới và chuyển đến · Mở trong thẻ ẩn danh · Sao chép liên kết |
| Văn bản thường | Sao chép · Tìm kiếm bằng Google |

- `javascript:`, `mailto:`, `tel:` không mở menu liên kết.
- Nhấn ngoài menu, vuộtcuộn, điều hướng hoặc mở menu khác → đóng menu ngay.
- `NV_EV_LONG` → `ctx_build()` → `draw_ctx()`; chọn mục → action tương ứng.

### 2.2 Thẻ nền / nhóm / ẩn danh

`struct tab` có `group` (0 = không nhóm) và `incognito`.
- `tab_open_bg()` tạo thẻ nền, chỉ tải khi người dùng chuyển tới.
- Nhóm được cấp id tăng (`Nhóm 1`, `Nhóm 2`…) và hiện hậu tố trong danh sách
  thẻ. Đây là nhãn nhóm, chưa có giao diện gộp thẻ kiểu Chrome.
- Thẻ ẩn danh không ghi `/opt/state/nova-history`, hiện biểu tượng trong thanh
  địa chỉ và hậu tố `· Ẩn danh`.

### 2.3 Copy/paste

- Clipboard là file text `/opt/state/clipboard`, dùng chung với toàn hệ thống.
- **Copy URL**: overflow menu → `Copy URL`.
- **Sao chép liên kết / Sao chép**: từ menu nhấn giữ tương ứng.
- **Paste**: khi đang sửa thanh địa chỉ (bàn phím mở), nhấn giữ ngay trong
  ô địa chỉ → nội dung clipboard được chèn vào cuối chuỗi; toast báo kết quả.
- `clipboard_set()` ghi file + toast; `clipboard_get()` đọc, bỏ CRLF;
  `clipboard_paste_url()` tôn trọng kích thước `url_edit[128]`.

## 3. Metadata và favicon

`Doc` (`tools/browser/browser.h`) có các trường: `favicon`, `fav_score`,
`description`, `og_title`, `og_image`, `theme_color`.

- `wml.c` đọc thuộc tính `<meta name|property content>` và
  `<link rel|href|sizes|type>` bằng `tag_attr()` (riêng, không dùng
  `tag_scan()`); entity HTML được decode, thẻ head không sinh dòng text.
- Chọn favicon theo tiêu chí ưu tiên của trình duyệt bằng `meta_link()`: bỏ `mask-icon`, ưu tiên
  `rel=icon`/`shortcut icon`, cộng điểm cho PNG và `sizes=32x32/48x48`, trừ
  điểm SVG (renderer C không decode SVG). `apple-touch-icon` chỉ thắng khi
  không có icon thường nào tốt hơn. `fav_score` reset mỗi lần parse.
- `main.c` cache tối đa 16 favicon tại `/opt/state/nova-cache/favicon`,
  **khoá theo URL icon** (không khoá theo URL trang) để một fallback cũ không
  che `<link rel=icon>` mới sau khi parse lại. Tải bằng `wget` (kể cả proxy
  VPN), decode PNG trực tiếp và mở container ICO: chọn entry lớn nhất rồi
  decode payload PNG hoặc DIB/BMP. URL lỗi được nhớ; `data:`, `blob:`,
  `about:`, `file:` và các scheme không tải được bị bỏ qua.
- Khi trang hiện tại có metadata → dùng icon đã chọn. Các shortcut, lịch sử,
  bookmark và thẻ chưa có metadata → fallback `scheme://host/favicon.ico`
  (giữ nguyên scheme; cắt `?`/`#`). `struct tab` lưu thêm `favicon` để thẻ đã
  tải vẫn hiện đúng icon khi chuyển sang thẻ khác.
- Favicon xuất hiện ở: thanh địa chỉ (ngay sau khoá), shortcut trang chủ,
  Recent pages, Bookmarks và Tabs. `og:title` làm tiêu đề trang/thẻ/lịch sử
  khi có; `theme-color` pha 14% vào nền toolbar.

## 4. Cấu trúc file

| File | Vai trò |
|---|---|
| `tools/browser/main.c` | UI + input + vòng đời app; menu, tab, clipboard, cache favicon |
| `tools/browser/wml.c` | Parser HTML/WML; giờ lưu thêm head metadata |
| `tools/browser/browser.h` | `Doc`, `MAX_*`, khai báo parser |
| `tools/browser/gen_icons.py` | Sinh mask Material Icons từ font repo |
| `tools/browser/icons_material.h` | 26 icon sinh tự động — **không sửa tay** |
| `tools/browser/preview.c` | Harness host: mock nova-ui, render PPM mọi màn hình |
| `docs/ui.md` | Tài liệu UI chung của OS |

Icon lấy từ **Material Icons / Google Fonts** (`https://fonts.google.com/icons`),
font `tools/ui-kit/fonts/MaterialIcons-Regular.ttf`, giấy phép Apache-2.0 tại
`tools/ui-kit/fonts/MaterialIcons-LICENSE.txt`.

## 5. Bảo trì

### Sinh lại icon

```sh
D:\Program\Python\python.exe tools\browser\gen_icons.py
```

Script cần Pillow (có trong Python của dự án). Muốn thêm icon: thêm cặp
`(tên, codepoint)` vào `ICONS` rồi chạy lại; dùng tên đó trong
`material_icon("ten", x, y, size, color)`.

### Preview host (không cần điện thoại)

```sh
cd tools/browser
PATH=/c/msys64/ucrt64/bin:$PATH gcc -O1 -w -D_GNU_SOURCE \
  -include ../../.hostbuild/hostcompat.h -I../ui-kit -Ivendor -I. \
  -o ../../.hostbuild/browser-bin preview.c js.c wml.c ../ui-kit/nova-kb.c \
  ../../.hostbuild/hostcompat.c ../../.hostbuild/browser-support.c \
  vendor/quickjs.c vendor/dtoa.c vendor/libregexp.c vendor/libunicode.c -lm
../../.hostbuild/browser-bin
python ../qeaf/ppm2png.py <scene>.ppm <scene>.png
```

Cảnh quan trọng: `home`, `page`, `menu`, `tabs`, `tabs-meta`, `history`,
`context-image`, `context-link`, `context-text`. Preview seeding là cache
**icon URL** (vd `https://youtube.com/favicon.ico`), không phải page URL;
trang mẫu có `mask-icon`, SVG, `apple-touch-icon` và PNG 32×32 để kiểm chứng
xếp hạng. Log in ra `meta: ...`.

### Build cho máy

Build aarch64 bằng `tools/build-ui.sh` / `build/make_rootfs.sh` trong WSL
(login shell, không cắt pipe). Không flash khi chưa có xác nhận; nếu flash,
chỉ ghi phân vùng `boot` và đối chiếu hash binary `nova-browser-c`.

## 6. Kiểm chứng đã làm

- Host preview biên dịch sạch, chạy hết các cảnh; ảnh kiểm tra không chồng
  chéo, chữ đủ chỗ cả theme tối/sáng.
- Log preview xác nhận metadata chọn đúng `favicon-32.png` (bỏ `mask.svg`,
  thắng `icon.svg` và `apple.png`); `og:title`, `description`, `theme-color`
  đều đọc đúng từ trang mẫu.
- Ảnh `page.png` và `tabs-meta.png` cho thấy cùng một favicon ở thanh địa chỉ
  và thẻ hiện tại; `home.png`/`history.png` dùng fallback
  `https://host/favicon.ico` cho các site không có metadata trong `Doc`.
- Menu nhấn giữ: ảnh (1 mục), liên kết (5 mục), văn bản (2 mục), overflow
  menu (9 mục) đều nằm trong màn hình 1080×2340.
- Chưa chạy cross-build aarch64 trong phiên này vì `wsl.exe` bị sandbox chặn.

## 7. Giới hạn biết

- ICO decode được payload PNG/DIB; SVG vẫn bị bỏ qua (renderer C không có
  SVG rasterizer). `data:`/`blob:` favicon cũng chưa hỗ trợ.
- Bookmark/history chỉ lưu URL nên dùng fallback origin; riêng tab lưu thêm
  icon đã chọn từ lần tải gần nhất.
- Nhóm thẻ chỉ là nhãn/id, chưa thu gọn được cả nhóm.
- Paste dùng nhấn giữ ô địa chỉ; chưa có phím tắt Ctrl+V trên bàn phím ảo.
- `description` và `og:image` đã lưu nhưng chưa có card xem trước dùng chúng.
