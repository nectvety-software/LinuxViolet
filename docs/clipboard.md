# Clipboard dùng chung (NovaLinux) — contract v2

Một clipboard cho toàn OS: văn bản, tệp/thư mục, ảnh và URI copy ở app nào cũng
dán được ở app khác. Trạng thái nằm trong `/opt/state/clipboard.d` nên sống
qua reboot và qua lần chuyển app.

| Tệp | Nội dung |
|---|---|
| `index` | mỗi dòng `<seq>\t<kind>\t<label>` (cũ nhất trước, khi đọc thì sắp mới nhất trước) |
| `<seq>.txt` | payload văn bản/URI (tối đa 256 KiB) |
| `<seq>.paths` | danh sách đường dẫn tuyệt đối, mỗi dòng một mục |
| `<seq>.cut` | **mới (contract v2):** tệp rỗng đánh dấu mục FILE/IMAGE được chọn bằng **Cắt** |
| `../clipboard` | tệp legacy "mục mới nhất" cho reader cũ |

`kind`: `1` text, `2` tệp/thư mục, `3` ảnh, `4` URI. Thư viện:
`tools/ui-kit/nova-clipboard.c` (`NOVA_CLIPBOARD_CONTRACT_VERSION = 2`,
component `0.2.0`).

## Vì sao dùng marker thay vì thêm trường vào index

Index vẫn giữ đúng 3 trường, nên app/QEAF cũ chỉ đọc index vẫn hiểu đúng: một
mục có marker `.cut` được chúng coi là **copy** (hành vi cũ), còn NovaFiles mới
đọc marker để **di chuyển**. Không có migration, không phá dữ liệu người dùng.

## API

```c
int nv_clip_add_files_mode(const char *const *paths, int n, int cut); /* cut=1 -> marker */
int nv_clip_mode(int idx);            /* NV_CLIP_MODE_COPY | NV_CLIP_MODE_CUT */
int nv_clip_add_file(const char *path);   /* luôn là COPY */
int nv_clip_remove(int idx);              /* xoá cả payload và marker */
```

`nv_clip_mode()` chỉ trả `CUT` cho entry `FILE`/`IMAGE`; text/URI luôn `COPY`.

## Hành vi trong NovaFiles

- Menu ngữ cảnh có thêm **"Cắt (di chuyển)"** cạnh "Sao chép".
- **Dán** một mục `CUT` = copy sang thư mục đích rồi xoá nguồn; khi đã chuyển
  **toàn bộ** mục thì entry clipboard được xoá (không dán lại được nữa).
- **Dán** một mục `COPY` giữ nguyên nguồn và giữ entry, nên dán được vào nhiều
  thư mục.
- **Trùng tên** không ghi đè: `photo.jpg` → `photo (1).jpg`.
- **Cắt rồi dán vào chính thư mục đang chứa nó**: không làm gì (không tạo bản
  `(1)`), entry vẫn còn trong clipboard.
- **Chặn tự lồng**: không cho dán thư mục vào chính nó hoặc thư mục con.
- Hộp thoại giới thiệu của NovaFiles hiện thêm `Clipboard v2`.

## Kiểm thử

Test host (không cần máy) — dựng từ `tools/files/preview.c` (include `main.c`)
để gọi trực tiếp `paste_clipboard_to()`:

```sh
bash tools/files/test-paste-host.sh      # in 14 mốc, kết thúc bằng PASTETEST OK
```

Harness nằm trong `tools/files/test-paste-host.c`, script dựng test là
`tools/files/test-paste-host.sh` (include `main.c` qua stub của
`tools/files/preview.c`, dùng `NOVA_STATE_DIR` tạm).

Kết quả đã chạy: cut → dán sang thư mục khác (nguồn mất, entry bị tiêu), copy →
dán (nguồn còn, entry còn, trùng tên thành `photo (1).jpg`), cut → dán vào cùng
thư mục (không làm gì, entry còn).

## Dùng chung engine với trình duyệt (kiểu Firefox)

Trình duyệt dùng engine chọn văn bản đầy đủ trong `tools/selection-rs`
(`nova-selection`): anchor/focus, kéo handle, mở rộng theo từ/đoạn, toolbar nổi,
paste có làm sạch và "grant" một lần cho script trang. Từ 2026-12-23 engine này
được **xuất ra C** để app native dùng chung thay vì mỗi app tự xử lý:

- `tools/selection-rs/src/ffi.rs` + `tools/selection-rs/include/nova_selection_ffi.h`
  — ABI C: `nvsel_new/free`, `nvsel_select*`, `nvsel_word_bounds`,
  `nvsel_select_word/paragraph`, `nvsel_copy/cut`, `nvsel_paste`,
  `nvsel_clip_has_text`, `nvsel_move_caret`. Offset là byte UTF-8, luôn được
  kéo về biên ký tự; không có panic đi qua biên FFI.
- `Cargo.toml` build thêm `staticlib` + `cdylib` (`libnova_selection.a/.so`).
- `tools/ui-kit/nova-sel.{h,c}` — cầu nối **nạp động** (`dlopen`, override bằng
  `NOVA_SEL_LIB`) để cây không có engine vẫn build/chạy được: mọi hàm có
  fallback thuần C (nova-clipboard + luật tách từ ASCII).
- `tools/ui-kit/nova-copypaste.c` (dùng bởi NovaFiles, khung chat Nova AI, ô
  nhập một dòng) giờ lấy `has_text`/`copy`/`paste` từ engine; phần chọn từ/đoạn
  Unicode vẫn do code C đảm nhiệm (đã Unicode-aware từ trước).

Kiểm thử:

```sh
bash tools/ui-kit/test-sel-host.sh   # chạy 2 lượt: có engine và fallback
cd tools/selection-rs && cargo test  # 42 test, gồm 2 test cho ABI C
```

Kết quả đã chạy: lượt có engine in `engine=1`, lượt fallback `engine=0`, cả hai
kết thúc `SELTEST OK`; `cargo test` 42/42 pass.

## Kích hoạt toàn OS (kiểu Windows)

Trước đây mỗi app tự quyết định Copy/Cut/Paste, nên một nút hay phím tắt ngoài
app không làm gì được. Giờ có **kênh yêu cầu** dùng chung: bất kỳ thành phần
nào (shell, bàn phím ảo, sheet lịch sử clipboard, daemon phím cứng, script)
ghi một yêu cầu vào `clipboard.d/cmd`, và app **đang giữ ô nhập** thực thi nó.

| Tệp | Nội dung |
|---|---|
| `clipboard.d/cmd` | một dòng `<ms>.<pid>	<action>`; app đọc xong thì xoá |

`action`: `1` copy, `2` cut, `3` paste, `4` select-all (trùng số với
`NV_CP_ACTION_*`). Yêu cầu không ai nhận trong **5 giây** bị bỏ (không có app
nào đang focus), nên một cú bấm lạc không "nổ" ở app mở sau đó.

API trong `nova-clipboard`:

- `nv_clip_request(action)` — gửi yêu cầu (atomic: ghi `.tmp` rồi `rename`).
- `nv_clip_take_request()` — app tiêu thụ; trả `0` khi không có gì, an toàn gọi
  mỗi vòng lặp (đã nối vào vòng lặp của NovaFiles ở cả `M_EDIT` và `M_INPUT`,
  và khung chat Nova AI).
- `nv_clip_promote(idx)` — đưa một mục lịch sử lên đầu (hành vi "chọn mục" của
  Win+V); mục gốc vẫn nằm trong lịch sử, bản trùng nội dung thì gộp chứ không
  nhân đôi.

### CLI `nova-clip`

Thành phần không link UI điều khiển clipboard qua CLI này (có trong ảnh ở
`/usr/bin/nova-clip`):

```sh
nova-clip copy | cut | paste | select-all   # nhắm vào app đang focus
nova-clip list                              # <idx> <kind> <label> [cut]
nova-clip text <n>                          # nội dung mục n
nova-clip pick <n> [--paste]                # đưa mục n lên đầu (rồi dán)
nova-clip add-text <t> | add-path <p> | add-uri <u>
nova-clip take                              # yêu cầu đang chờ (0 = không)
nova-clip clear
```

Kiểm thử host: `bash tools/clipctl/test-clipctl-host.sh` → `CLIPCTL OK (
15 checks)` (chạy trong `NOVA_STATE_DIR` tạm, không đụng state thật).

## Bảng nhớ tạm (sheet lịch sử dùng chung)

`tools/ui-kit/nova-clip-history.{h,c}` + `nova-clip-history-ui.c` — component
`0.1.0` vẽ danh sách `clipboard.d` phía trên UI app, dùng đúng thư viện
clipboard/selection của trình duyệt (`nova-copypaste` → `nova-selection`):

- **Mở:** giữ (long-press) nút **Dán** trên thanh nổi chọn văn bản. Nút Dán có
  ở mọi app đã gắn `nova-copypaste` (NovaFiles editor + ô nhập, khung chat
  Nova AI), nên đây là cùng một cử chỉ ở mọi nơi.
- **Chọn:** chạm một dòng → `nv_clip_promote(idx)` đưa mục đó lên đầu rồi
  `nv_clip_request(NV_CLIP_ACT_PASTE)`; app dán vào ô đang focus qua kênh yêu
  cầu ở mục trên. Mục gốc vẫn còn trong lịch sử.
- **Đóng:** chạm ra ngoài sheet.
- Sheet tối đa 6 dòng, cao ≤ nửa màn hình, neo đáy, vẽ **sau cùng** nên phủ
  mọi thứ bên dưới; dòng hiện `loại · nhãn`, thêm `(cắt)` cho mục cắt.

Mô hình (plan/hit/tap/row_label) **không** phụ thuộc nova-ui nên test được trên
host; chỉ `nv_cliph_draw()` cần `libnova-ui`.

```sh
bash tools/ui-kit/test-cliph-host.sh   # 22 mốc, kết thúc CLIPHTEST OK
```

Đã nạp lên máy ảnh `out/boot-clip3.img` (sha256 `06e7fc45…`) và xác nhận trên
thiết bị: `/usr/bin/nova-clip list/text/copy/take/pick --paste` chạy đúng.

## Tích hợp vào app mới: 4 lời gọi (đã có sẵn trong OS)

Engine chọn/copy/clipboard nằm trong ảnh như một phần của OS — app không tự
viết lại. `nova-clip-os` gói toàn bộ phần keo dán:

```c
#include "nova-clip-os.h"
static struct nv_clip_os cos;

int act = nv_clip_os_tick(&cos);                        /* trong vòng lặp */
if (act) { app_cp_apply(act); redraw(); }
if (nv_clip_os_tap(&cos, x, y)) { redraw(); return; }   /* đầu tap handler */
if (nv_clip_os_long(&cos, &cp_tb, x, y, W(), H())) { redraw(); return; }
nv_clip_os_draw(&cos, 2);                               /* cuối draw() */
```

`app_cp_apply()` chỉ dispatch 4 action sang `nv_cp_apply()`. Thư viện trong ảnh:
`libnova-{clipboard,copypaste,clip-history,clip-os}.a` + `libnova_selection.a`
(bản aarch64-unknown-linux-gnu); build mẫu: `build/build_native_clip_apps.sh`,
danh sách archive trong `build/make_rootfs.sh` (`VQE_UI_LIBS`).

Các app trong ảnh dùng chung đường này: NovaFiles, Nova AI và shell (bảng
Clipboard của shell). Trình duyệt C `nova-browser-c` từng dùng glue này đã bị
gỡ khỏi ảnh ngày 2026-12-23 — trình duyệt của OS là Firefox. Quy tắc + cạm bẫy đầy đủ:
`.agents/prompts/clipboard-integration.md` và skill
`.opencode/skills/novalinux-clipboard/SKILL.md`.

```sh
bash tools/ui-kit/test-clipos-host.sh   # 17 mốc, CLIPOSTEST OK
```
