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
