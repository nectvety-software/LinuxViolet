# Thư viện chọn & Copy/Paste dùng chung (`org.novalinux.copy-paste`)

> Đóng gói `.vqe`: `novalinux-copy-paste-0.1.0.vqe` (id
> `org.novalinux.copy-paste`, phụ thuộc `org.novalinux.clipboard` và
> `org.novalinux.ui`). Nguồn chuẩn: `tools/ui-kit/nova-copypaste.{h,c}` +
> `nova-copypaste-ui.c`. Xem thêm [`os-libraries.md`](os-libraries.md),
> [`clipboard.md`](clipboard.md), [`BROWSER_SELECTION.md`](BROWSER_SELECTION.md).

Firefox có bộ chọn văn bản DOM đầy đủ riêng (`tools/selection-rs`). Các ứng
dụng C dùng framebuffer của OS (Files, Nova AI, …) dùng thư viện C này để có
cùng mô hình thao tác: **nhấn giữ chọn từ/dòng → thanh nổi Sao chép / Cắt /
Dán / Chọn tất cả → thao tác với clipboard hệ thống dùng chung**.

## 1. API chính (`nova-copypaste.h`)

Offset là **byte UTF-8** trong buffer do ứng dụng sở hữu (giống
`selection-rs`); thư viện không cấp phát hay giữ con trỏ buffer.

### Chọn văn bản

```c
struct nv_cp_sel { size_t anchor, focus; int active, dragging; };

void nv_cp_reset/clear(struct nv_cp_sel *sel);
void nv_cp_collapse(struct nv_cp_sel *sel, size_t byte_offset);
int  nv_cp_select_word(sel, text, len, byte_offset);      /* từ tại vị trí */
int  nv_cp_select_line(sel, text, len, byte_offset);      /* cả dòng */
int  nv_cp_select_word_or_line(sel, text, len, offset);   /* fallback dòng */
int  nv_cp_select_all(sel, len);
int  nv_cp_select_range(sel, a, b, len);
int  nv_cp_extend(sel, byte_offset, len);                 /* kéo mở rộng */
int  nv_cp_has_selection(sel);
void nv_cp_range(sel, &start, &end);
size_t nv_cp_utf8_prev/next(text, len, offset);
void nv_cp_line_bounds(text, len, offset, &start, &end);
```

- Từ được nhận diện theo Unicode: chữ ASCII, `_`, chữ có dấu tiếng Việt và
  dấu tổ hợp (`combining marks`) thuộc cùng một từ; khoảng trắng/dấu câu
  Unicode tách từ.
- Nhấn vào khoảng trắng: `nv_cp_select_word` trả `0` (không chọn) và xoá
  vùng chọn cũ; `nv_cp_select_word_or_line` fallback chọn cả dòng (phù hợp
  ô nhập ngắn hoặc dòng trống).

### Clipboard & sửa buffer

```c
int nv_cp_copy(sel, text, len);                 /* chép vùng chọn */
int nv_cp_copy_text(text, len);                 /* chép văn bản bất kỳ */
int nv_cp_cut(sel, buf, &len);                  /* chép + xoá vùng chọn */
int nv_cp_paste(sel, buf, &len, cap, multiline);/* dán thay vùng chọn/caret */
int nv_cp_delete(sel, buf, &len);
int nv_cp_replace(sel, buf, &len, cap, text, text_len, multiline);
int nv_cp_paste_text(out, cap, multiline);      /* chỉ chuẩn hoá clipboard */
int nv_cp_sanitize(in, in_len, out, cap, multiline);
int nv_cp_apply(sel, action, buf, &len, cap, multiline);
int nv_cp_has_text(void);
```

- `multiline=1`: giữ xuống dòng (`\n`), tab → khoảng trắng, bỏ ký tự điều
  khiển và zero-width (`U+200B/U+200C/U+FEFF`).
- `multiline=0`: xuống dòng → khoảng trắng, cắt khoảng trắng đầu/cuối.
  Không bao giờ cắt giữa một ký tự UTF-8 khi đầy buffer.
- `nv_cp_apply` nhận `NV_CP_ACTION_COPY/CUT/PASTE/SELECT_ALL`, trả số byte
  thao tác (hoặc `-1` khi lỗi/rỗng).

### Thanh công cụ nổi

```c
struct nv_cp_toolbar_spec spec;
nv_cp_toolbar_spec_default(&spec);   /* item_w=150, h=88, pad=14, gap=16 */
int nv_cp_toolbar_plan(&tb, &spec, bx, by, bw, bh,
                       screen_w, screen_h, top_limit, bottom_limit,
                       has_selection, editable, has_clipboard);
int nv_cp_toolbar_hit(&tb, x, y);    /* trả NV_CP_ACTION_* hoặc 0 */
void nv_cp_toolbar_draw(&tb, 2);     /* vẽ bằng nova-ui (Roboto/theme) */
void nv_cp_toolbar_hide(&tb);
```

- Hành động khả dụng: `Sao chép` (khi có vùng chọn), `Cắt` (vùng chọn +
  editable), `Dán` (editable + clipboard có text), `Chọn tất cả`.
- Vị trí ưu tiên phía trên bbox vùng chọn, fallback phía dưới, kẹp trong
  `[margin, screen_w-margin]` và `[top_limit, bottom_limit]` (ví dụ trên bàn
  phím). Trả `0` nếu không đủ chỗ.
- `nv_cp_hit_offset(text, len, rel_x, scale)` và
  `nv_cp_text_width(text, len, scale)` dùng đúng font `nv_textw()` để đổi
  toạ độ chạm ↔ byte offset và vẽ highlight.

## 2. Tích hợp trong ứng dụng

### Files (`tools/files/main.c`)

- **Editor văn bản**: nhấn giữ → chọn từ (hoặc dòng nếu chạm khoảng trắng),
  kéo để mở rộng, thả tay hiện thanh nổi. Sao chép/Cắt/Dán/Chọn tất cả sửa
  trực tiếp buffer `edit_buf` (giữ `edit_len/edit_cur/edit_dirty`); gõ phím
  hoặc chạm vùng khác sẽ thay/xoá vùng chọn. Hàng nút dưới editor vẫn giữ
  *Sao chép toàn bộ* / *Dán* và dùng cùng thư viện.
- **Hộp nhập một dòng** (đổi tên, thư mục mới, PIN): nhấn giữ → chọn từ/dòng,
  thanh nổi Sao chép/Cắt/Dán/Chọn tất cả; nút *Dán* cũng dùng
  `nv_cp_paste_text` để chuẩn hoá.

### Nova AI (`tools/nova-ai/main.c`)

- Ô nhập tin nhắn: nhấn giữ → chọn từ/dòng (hiển thị highlight), kéo mở
  rộng, thanh nổi phía trên ô nhập. Copy/Cut/Paste/Select All cập nhật
  `input/input_len`; gõ bàn phím hoặc dán từ panel clipboard của bàn phím
  thay thế vùng chọn nếu có.

### Trình duyệt C (`tools/browser/main.c`) — đã xoá 2026-12-23

> App C không còn trong repo; mô tả dưới đây là lịch sử.

- Thanh địa chỉ (`url_edit`/`url_len`): nhấn giữ chọn từ (fallback cả dòng),
  kéo mở rộng vùng chọn, thả tay hiện thanh nổi phía trên thanh địa chỉ;
  Sao chép/Cắt/Dán/Chọn tất cả sửa trực tiếp buffer và `url_len`. Gõ phím hoặc
  Backspace thay thế vùng chọn; chạm ra ngoài bỏ chọn.
- Highlight vùng chọn vẽ bằng `nv_fill` + `nv_text` tại đúng cột ký tự
  (`nv_cp_text_width`/`nv_cp_hit_offset`), nên khớp font của `draw_address()`.

### Ứng dụng khác

- Shell VQE, launcher, bàn phím, trình duyệt C/Rust đã dùng chung clipboard
  qua `org.novalinux.clipboard`; ứng dụng C mới chỉ cần thêm
  `#include "nova-copypaste.h"` và link `libnova-copypaste.a` (đã nằm trong
  bundle `org.novalinux.osui` / `VQE_UI_LIBS`).

## 3. Kiểm thử

- Host test: `tools/ui-kit/test_copypaste.c` — **39 test** (UTF-8/tiếng Việt,
  từ/dòng, copy/cut/paste, sanitise, giới hạn buffer, toolbar plan/hit,
  hit-test). Lệnh:
  ```sh
  gcc -Wall -Wextra -O1 -I tools/ui-kit tools/ui-kit/test_copypaste.c \
      tools/ui-kit/nova-copypaste.c tools/ui-kit/nova-copypaste-ui.c \
      tools/ui-kit/nova-clipboard.c -o /tmp/test_copypaste
  /tmp/test_copypaste
  ```
- Gói `.vqe`: build/pack/verify/resolve bởi `tools/vqe-os/vqe_os.py`, mirror
  sang `VQEAFEngine/libs/novalinux-osui/vqe/`.
