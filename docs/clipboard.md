# Bộ nhớ tạm hệ thống (clipboard dùng chung)

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.clipboard` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

NovaLinux có **một** clipboard cho toàn hệ điều hành. Mọi app (Files,
trình duyệt C/Rust, editor, launcher) đọc/ghi cùng một kho, nên copy ở app
này dán được ở app kia, và lịch sử được giữ qua khởi động lại máy.

## Định dạng lưu trữ (hợp đồng dùng chung)

Thư viện C: `tools/ui-kit/nova-clipboard.{c,h}` (`nv_clip_*`). Thư mục
trạng thái lấy từ biến môi trường `NOVA_STATE_DIR` (mặc định
`/opt/state`), tiện cho test host.

| Đường dẫn | Nội dung |
|---|---|
| `<state>/clipboard.d/index` | Mỗi dòng `<seq>\t<kind>\t<label>`; seq tăng dần, mục mới nhất ở cuối |
| `<state>/clipboard.d/<seq>.txt` | Payload văn bản (kind TEXT) hoặc URI (kind URI) |
| `<state>/clipboard.d/<seq>.paths` | Payload tệp: mỗi dòng một đường dẫn tuyệt đối (FILE/IMAGE) |
| `<state>/clipboard` | File legacy: bản sao mục mới nhất (dòng đầu là văn bản/đường dẫn/URI mới nhất) để các bản đọc cũ vẫn hoạt động |

- Loại (`kind`): `1`=TEXT, `2`=FILE (một hoặc nhiều đường dẫn),
  `3`=IMAGE (một tệp ảnh), `4`=URI (liên kết/URL ảnh).
- Giữ tối đa **24 mục** mới nhất; mục cũ hơn bị xoá payload + dòng index.
- Sao chép nội dung **trùng hệt** mục đã có: mục cũ bị bỏ, mục mới lên đầu
  (không nhân bản).
- Văn bản lưu tối đa 256 KiB/mục (cắt ở mức này khi copy).
- Migration một lần: nếu chưa có index mà file legacy có nội dung, nội
  dung đó thành mục TEXT đầu tiên.

## API C (`nova-clipboard.h`)

```c
int nv_clip_count(void);                       /* số mục */
int nv_clip_kind(int idx);                     /* 0 = mới nhất; -1 sai idx */
int nv_clip_label(int idx, char *out, size_t cap);
int nv_clip_text(int idx, char *out, size_t cap);   /* TEXT/URI */
int nv_clip_path_count(int idx);
int nv_clip_paths(int idx, char *out, size_t cap);  /* '\n'-separated */
int nv_clip_latest_text(char *out, size_t cap);     /* 1 = có, 0 = trống */
int nv_clip_latest_file_idx(void);                  /* idx FILE/IMAGE mới nhất */
int nv_clip_add_text(const char *text);
int nv_clip_add_file(const char *path);        /* đuôi ảnh -> IMAGE */
int nv_clip_add_files(const char *const *paths, int n);
int nv_clip_add_uri(const char *uri);
int nv_clip_remove(int idx);
void nv_clip_clear(void);
```

Các app Rust (music/video player) dùng cùng kho qua FFI mỏng trong
`tools/media-rs/native/vui.c` (`vui_clip_add_text/uri/file`, bọc ở
`nova_ui::clip_*` trong `crates/nova-ui-rs/src/lib.rs`).

## Điểm nối UI hiện có

- **Files**
  - Nhấn giữ một mục → menu: *Sao chép* (thêm vào clipboard hệ thống),
    *Dán \<tên>* (khi có mục FILE/IMAGE; mở picker thư mục đích, dán mọi
    đường dẫn của mục). Dán không xoá mục khỏi clipboard.
  - Trình đọc văn bản: nhấn giữ → sao chép toàn bộ văn bản.
  - Trình xem ảnh: nhấn giữ → sao chép ảnh (mục IMAGE).
  - Editor: hàng nút *Huỷ / Sao chép / Dán / Lưu* — Sao chép = toàn bộ tài
    liệu, Dán = chèn văn bản clipboard mới nhất tại con trỏ; nhấn giữ một
    dòng → sao chép dòng đó.
  - Hộp nhập một dòng (đổi tên, thư mục mới, PIN): nút *Dán* chèn văn bản
    clipboard mới nhất (cắt theo độ dài trường).
- **Trình duyệt C (`nova-browser-c`)**: *Sao chép* văn bản/liên kết/URL
  trong menu nhấn giữ và ô menu chính ghi vào clipboard dùng chung; menu
  ảnh có thêm *Sao chép ảnh* (ảnh `file://` → mục IMAGE, còn lại → mục
  URI). Dán vào thanh địa chỉ: nhấn giữ ô địa chỉ (hành vi cũ, nay đọc từ
  kho dùng chung).
- **Trình duyệt Rust (`nova-browser`, mặc định)**: `clipboard_set()` ghi
  vào kho dùng chung qua FFI; menu ảnh có *Sao chép ảnh* tương tự bản C.

## Cầu nối clipboard Gecko/Firefox (X11)

Firefox ESR chạy trong `geckoroot` dùng GTK `nsClipboard`: thao tác Copy/Paste
thông thường đi qua selection X11 `CLIPBOARD`; GTK xử lý các target/MIME như
`TARGETS`, `UTF8_STRING`, `TEXT` và `text/plain`. `PRIMARY` là vùng chọn chuột
riêng của X11, không đồng nghĩa clipboard Ctrl+C/Ctrl+V.

`tools/display-bridge/phone/nova-clipboardd.c` là cầu nối ở cấp phiên X11:

- Theo dõi thay đổi owner của selection `CLIPBOARD` bằng XFixes; khi Firefox
  hoặc ứng dụng X11 khác Copy, yêu cầu `UTF8_STRING` (fallback `STRING`) và
  nhập nội dung vào `nova-clipboard.c` → lịch sử `/opt/state/clipboard.d`.
- Theo dõi sequence mới trong `clipboard.d/index`; khi app NovaLinux ghi text
  qua C hoặc Rust `OsClipboard`, daemon nhận làm owner `CLIPBOARD` và phục vụ
  `TARGETS`, `UTF8_STRING`, `TEXT`, `text/plain;charset=utf-8`, `STRING` cho
  Firefox/GTK và các client X11 khác.
- Chỉ xử lý `CLIPBOARD`, không chiếm `PRIMARY`; được khởi chạy sau Xorg trong
  `tools/display-bridge/xorg/harness.sh` và dừng cùng phiên Firefox. Có
  `tools/display-bridge/phone/deploy-clipboardd.sh` để chỉ triển khai daemon
  (không build/ghi đè `nova-phone`, `nova-touch` hoặc `firefox-ui`). Không
  sửa GTK/Gecko, không thay `nova-clipboard.c`, bàn phím hoặc UI hiện có.

Giới hạn hiện tại của cầu nối: text thuần UTF-8 tối đa 256 KiB; chưa hỗ trợ
X11 `INCR` cho payload lớn, HTML/RTF, ảnh, file URI hoặc Wayland selection.
Chế độ Weston/Wayland không bật daemon này. Quyền truy cập clipboard từ
JavaScript trang web vẫn phải do chính sách bảo mật của Gecko kiểm soát;
không cấp quyền đọc clipboard chỉ vì daemon đang chạy. Cần nghiệm thu trên
máy bằng Copy/Paste giữa Firefox ↔ Files/Editor và kiểm tra tiếng Việt trước
khi đưa binary mới vào ảnh hệ điều hành.

## Cỡ chữ hệ thống

> Tóm tắt quy tắc font/cỡ chữ theo cài đặt OS ở [fonts.md](fonts.md); mục này
> ghi chi tiết cài đặt và hành vi.

Cài đặt → Trợ năng → **Kích thước chữ**: 5 mức Nhỏ 85% / Mặc định 100% /
Lớn 115% / Rất lớn 130% / Cực lớn 150%, lưu phần trăm ở
`/opt/state/font_scale` (70..200). Từ 2026-12-19 còn có
Cài đặt → Hiển thị → **Tùy chỉnh hiển thị**: phông chữ (Roboto, Montserrat,
Ubuntu, DejaVu Mono), cùng 5 mức cỡ chữ, độ đậm (Chuẩn/Đậm vừa/Đậm), chữ
nghiêng và thu phóng màn hình (Mặc định 100% / Chữ lớn 110% / Lớn 120%,
`/opt/state/display_scale` cho toàn bộ layout shell), lưu ở
`/opt/state/font_family`, `font_weight`, `font_italic`; nút
Đặt lại mặc định xoá ba file và trả cỡ chữ về 100% (không đặt lại
`display_scale`). Áp dụng theo tầng:

- App nova-ui: `nv_font_scale_percent()`/`nv_font_scale_set()` trong
  `nova-ui.c` — `nv_text()`/`nv_textw()` tự nhân cỡ glyph và tự áp
  phông/độ đậm/nghiêng (đường TTF; fallback bitmap chỉ nhân cỡ), app giữ
  nguyên tham số `s` cho hình học. Giá trị được cache trong tiến trình: đổi
  trong Cài đặt áp dụng ngay cho shell ("Đang dùng" đổi sau khi mở lại app
  nova-ui).
- Shell VQE: `shell_font()` nhân cỡ theo cùng file; cache font khoá theo
  cỡ hiệu dụng + phông + độ đậm + nghiêng nên đổi mức áp dụng ngay khi vẽ
  lại màn hình. Độ đậm/nghiêng là tổng hợp (thêm mực ngang, shear glyph)
  trong `vqe_font_open_style()` và đường TTF của `nova-ui.c`.
- App QEAF: runtime `qeaf-run` ánh xạ **chỉ cỡ chữ** xuống API ABI v8
  `font_scale_percent` (đọc `/opt/state/font_scale`, kẹp 85–150; v6/v7 trả
  100); app nhân cỡ chữ Material của mình theo `qeaf_font_scale_percent()`
  (xem VQEAFEngine `docs/OS_SERVICES.md`). ABI v8/v9 **chưa** có API cho
  `font_family`/`font_weight`/`font_italic` — đó là cài đặt native OS, QEAF
  không nhận và không đọc trực tiếp `/opt/state/font_*`. Chi tiết đầy đủ:
  [fonts.md](fonts.md).

Lưu ý giới hạn: layout cố định (hàng cao cố định) không reflow — ở mức
130–150% chữ dài có thể tràn ô như các hệ thống font-scale đơn giản khác.

## Bàn phím

Vẫn đúng `docs/keyboard.md`: một bàn phím hệ thống (`nova-kb.c`). Các app
nova-ui có nút Dán riêng ở trường nhập (editor/hộp nhập của Files, nhấn giữ
ô địa chỉ ở browser); ngoài ra thanh công cụ bàn phím dùng chung có nút
Clipboard mở lịch sử 24 mục để dán (Files/browser/launcher/shell VQE qua
picker riêng, runtime QEAF `qeaf-run` tự vẽ overlay bằng `kb_clip_*`).
Quy tắc cấm tự vẽ bàn phím và đặc tả `qeaf_ime_*`/clipboard cho VQEAFEngine
nằm ở `D:\desktop-webapps\VQEAFEngine\docs\KEYBOARD.md`,
`docs/OS_SERVICES.md`, `docs/KEYBOARD_PROMPT.md` và
`docs/OS_SERVICES_PROMPT.md`; skill agent ở
`ai/skills/qeafengine-agent/references/os-services.md` (đã đồng bộ sang
`.agents/skills/qeafengine-agent/`).

## Chọn tất cả / Sao chép / Cắt / Dán toàn hệ thống (kiểu Firefox)

Từ 2027-01-02, bảng lịch sử Clipboard trong bàn phím hệ thống có thêm
**hàng thao tác văn bản** gồm 4 nút: **Chọn tất cả**, **Sao chép**, **Cắt**,
**Dán** — hoạt động giống hành vi chọn-all của Firefox và áp dụng cho MỌI
trường nhập trong HĐH, không chỉ trình duyệt:

- `tools/ui-kit/nova-kb.c`: `kb_clip_draw()`/`kb_clip_tap()` vẽ và bắt tap
  hàng nút ở `[g->y + 44u, g->y + 88u)` (danh sách lịch sử dịch xuống
  `g->y + 88u`). Trả về các mã mới `KB_CLIP_SELALL (-5)`, `KB_CLIP_COPY
  (-6)`, `KB_CLIP_CUT (-7)`, `KB_CLIP_PASTE (-8)` (xem `nova-kb.h`).
- `kb_edit_apply()` (nova-kb.c/h) là một điểm áp dụng duy nhất trên buffer
  văn bản NUL-terminated: SELALL đánh dấu chọn cả ô (`*sel_all`, giữ panel
  mở để bấm tiếp); COPY đẩy toàn bộ ô vào clipboard dùng chung
  (`nv_clip_add_text`); CUT đẩy rồi xoá trắng ô; DÁN chèn dòng mới nhất
  (`nv_clip_latest_text`) tại con trỏ, thay toàn bộ ô khi đang chọn-all
  (qua `nv_clip_sel_replace`). Sau COPY/CUT/DÁN panel tự đóng.
- Đã nối cho: nova-ai (ô chat), Files (cả editor `M_EDIT` lẫn hộp nhập
  `M_INPUT`; mật mã bị chặn cắt/chép), iot (trường thêm thiết bị) và
  browser-c (ô địa chỉ; thao tác chọn trên nội dung trang giữ nguyên đường
  riêng `nv_clip_sel_action`). Lịch (calendar) không có trường nhập nên
  bỏ qua.
- Trạng thái clipboard vẫn là một nguồn duy nhất `/opt/state/clipboard.d/`
  — Cut/Copy từ bất kỳ app nào nhìn thấy được ở mọi app khác.

Kiểm chứng trên máy (Redmi Note 7 Pro, nova-ai): gõ "Xin chao" → mở panel
→ Chọn tất cả → Sao chép → `clipboard.d` có mục mới `Xin chao` (seq 9) →
Cắt (ô trống) → Dán → ô hiển thị lại "Xin chao" (khung hình
`clip_panel.png`, `clip_after_paste.png`).
