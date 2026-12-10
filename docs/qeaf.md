# QEAF runtime trên NovaLinux

`qeaf-run` chạy ứng dụng QEAF native (`.qen`) đã đóng gói bằng SDK
`D:\desktop-webapps\VQEAFEngine` trên violet: không libc, không LVGL, không
Android. Module ARM64 freestanding chỉ giao tiếp với runtime qua bảng hàm
`qeaf_app_api_v6` (hoặc bảng cũ hơn tương thích ngược).

Nguồn: `tools/qeaf/` (README gốc: `tools/qeaf/README.md`).

## 1. Ba định dạng gói

| Định dạng | Nội dung | Xử lý trên máy |
|---|---|---|
| `.qeapp` | ZIP: `manifest.json`, module `.qen` (vd. `native/arm64/app.qen`), `assets/`, `SIGNATURE` | `qeaf-install` cài vào `/opt/apps/<id>`; launcher chạy qua `run.sh` |
| `.vqea` | ZIP phân phối: `manifest.vqea.json`, `payload/*.qeapp`, tuỳ chọn `fonts/`, `advanced/`, `SIGNATURE` | `qeaf-install` bung payload `.qeapp` rồi chép thêm `fonts/`, `advanced/` |
| `.vqea-run` | File thực thi duy nhất: ELF `qeaf-run` + tar.gz của thư mục app + footer | Tự giải nén vào `/tmp` rồi chạy (kiểu AppImage) |

Giới hạn runtime kiểm tra khi đóng gói (`qecompile.py`):

- Tối đa **32 entry** trong ZIP, tổng **≤ 512 KiB**.
- Đường dẫn entry < 128 byte (giới hạn của runtime violet).
- `assets/icon.rgba` bắt buộc: 64×64 BGRA = **16384 byte**.
- Tổng output `print` của app ≤ **511 byte**.
- `SIGNATURE` được SDK sinh (`package_signature`) và kiểm tra bằng
  `validate_package`.

### Manifest `.qeapp` (format_version 2)

```json
{
  "format": "qeapp",
  "format_version": 2,
  "abi_version": 6,
  "runtime": "native",
  "id": "org.novalinux.hello",
  "name": "Hello QEAF",
  "version": "1.0.0",
  "entry": "native/arm64/app.qen",
  "icon": "assets/icon.rgba",
  "architecture": ["arm64"],
  "permissions": ["ui.display", "input.receive"]
}
```

Các trường khác của SDK (`description`, `publisher`, `author`, `font`,
`min_os`, `dependencies`, `signature`) được phép có nhưng runtime không bắt
buộc.

### Manifest `.vqea`

```json
{
  "format": "vqea",
  "format_version": 1,
  "id": "org.novalinux.hello",
  "name": "Hello QEAF",
  "version": "1.0.0",
  "entry": "payload/hello.qeapp",
  "package": { "path": "payload/hello.qeapp" },
  "fonts": [],
  "advanced": { "features": [] }
}
```

### Bundle tự chạy `.vqea-run`

`tools/qeaf/qeaf-bundle.py` nối: bản copy của `qeaf-run` + tar.gz thư mục app
+ footer nhị phân gồm magic **`QEAFBNDL`** và offset/độ dài (struct
`<8sQQII>`, little-endian). Khi chạy, `qeaf-run` nhận diện footer, giải nén
payload vào thư mục tạm và chạy như app bình thường.

## 2. Module `.qen`

Header cố định **64 byte, little-endian** (định nghĩa bởi SDK
`compiler/qen.py`, kiểm tra bởi `tools/qeaf/src/qen_loader.c`):

| Offset | Kích thước | Trường |
|---|---|---|
| 0 | 9 | magic `"QEAF-QEN1"` |
| 9 | 1 | module_version = 1 |
| 10 | 1 | abi_version (2–6) |
| 11 | 1 | arch: 1 = arm64, 2 = x86_64 |
| 12 | 1 | flags = 0 |
| 13 | 2 | header_size = 64 |
| 15 | 2 | section_count (≤ 16) |
| 17 | 4 | module_size (phải bằng kích thước file) |
| 21 | 4 | code_size |
| 25 | 4 | rodata_size |
| 29 | 4 | data_size |
| 33 | 4 | bss_size (zero-fill, không nằm trong file) |
| 37 | 4 | entry_offset (offset trong code) |
| 41 | 4 | imports_size |
| 45 | 4 | exports_size |
| 49 | 4 | FNV-1a32 của payload |
| 53 | 2 | min_api (u16) |
| 55 | 9 | reserved |

Payload nối tiếp theo thứ tự: `code | rodata | data | imports | exports`.

- imports: danh sách chuỗi NUL-terminated. Module ABI vN phải imports đúng
  `qeaf_app_api_vN`; loader từ chối tên import khác hoặc ABI không khớp máy.
- exports: bản ghi `tên\0 + offset u32`. Bắt buộc có `create`; `start`,
  `stop`, `destroy` cần thiết; `pause`/`resume` và `on_input` tuỳ chọn.
- Giới hạn: module ≤ 8 MiB; chỉ chấp nhận relocation PC-relative
  (`-fPIC`), không có libc, không bảng nhảy (`-fno-jump-tables`).

Loader map toàn bộ module bằng một `mmap` RWX, rồi `mprotect` phần code
thành RX (kể cả khi code nhỏ hơn một page — bug NX từng gặp trên host) và
flush cache. `arch` được so với kiến trúc runtime (`__aarch64__` = 1,
`__x86_64__` = 2), sai thì từ chối.

## 3. ABI v6

Bảng hàm `qeaf_app_api_v6` (thứ tự cố định, phần đầu tương thích ngược
v2→v5). Trên arm64 struct dài 112 byte (2 word header + 13 con trỏ):

```c
typedef struct {
    uint32_t size;             /* sizeof(qeaf_app_api_v6) */
    uint32_t abi_version;      /* 6 */
    /* v2 prefix */
    void (*log_utf8)(const char *message);
    int  (*draw_text)(int x, int y, const char *utf8);
    int  (*request_permission)(const char *permission);
    int  (*read_file)(const char *path, void **out, size_t *size);
    void (*free)(void *ptr);
    /* v3 */
    int  (*blit_pixels)(int x, int y, int w, int h, int stride,
                        const uint16_t *rgb565);
    int  (*read_file_part)(const char *path, uint32_t offset,
                           size_t size, void *out);
    /* v4 */
    int  (*draw_text_weighted)(int x, int y, const char *utf8,
                               uint32_t weight);
    /* v5 */
    int  (*layout_split_weighted)(int x, int y, int w, int h,
                                  uint32_t axis, const uint32_t *weights,
                                  uint32_t n, uint32_t gap,
                                  qeaf_rect_t *out);
    /* v6 */
    int  (*measure_text)(const char *utf8, uint32_t size_px,
                         qeaf_text_metrics_t *out);
    int  (*draw_text_ex)(int x, int y, const char *utf8,
                         uint32_t size_px, uint32_t weight,
                         uint16_t fg, uint16_t bg);
    int  (*fill_rounded_rect)(int x, int y, int w, int h,
                              int radius, uint16_t color);
    int  (*draw_elevation)(int x, int y, int w, int h,
                           int radius, uint32_t level);
} qeaf_app_api_v6;
```

Canvas và font:

- Canvas logic **720×1560**, RGB565; runtime phóng 1.5× ra 1080×2340
  XRGB8888 khi present.
- Glyph 8×8 raster; `size_px` được làm tròn xuống bội số 8
  (`scale = size_px / 8`), ký tự không phải ASCII vẽ thành `?`.
- Thang cỡ chữ Material: `CAPTION 16`, `LABEL 20`, `BODY 24`, `TITLE 32`,
  `HEADLINE 48`, `DISPLAY 64`.
- `draw_text_ex` vẽ nền cho từng ô glyph (fg/bg RGB565) nên không bị bóng
  khi vẽ lại; `fill_rounded_rect`/`draw_elevation` dùng span nguyên thuỷ
  trong header (`qeaf_rounded_rect_row`) để host và máy cho kết quả
  pixel-identical.
- `layout_split_weighted` chia tỉ lệ kiểu LVGL flex-grow; phần dư pixel
  được phát lần lượt cho các rect đầu.

Lưu ý header: `draw_text` nhận UTF-8 nhưng glyph chỉ ASCII — chuỗi tiếng
Việt có dấu sẽ thành `?`.

## 4. Lifecycle và input

```c
void *create(const qeaf_app_api_v2 *api);  /* trả handle, NULL = lỗi */
int   start(void *h);
int   pause(void *h);      /* tuỳ chọn */
int   resume(void *h);     /* tuỳ chọn */
int   stop(void *h);
void  destroy(void *h);
void  on_input(void *h, const qeaf_input_event_t *ev); /* tuỳ chọn */
```

`qeaf_input_event_t`: `{ uint32_t type; uint32_t code; int32_t x, y;
uint32_t pressed; }` với `type` = `QEAF_INPUT_KEY (1)` hoặc
`QEAF_INPUT_TOUCH (2)`; toạ độ theo canvas 720×1560. `on_input` chỉ được
gọi khi quyền `input.receive` được cấp.

Runtime thực hiện `create → start → (pause/resume) → stop → destroy`, thoát
khi phím POWER hoặc lỗi module.

## 5. Quyền

| Chuỗi trong manifest | Bit | Ý nghĩa |
|---|---|---|
| `ui.display` | 1<<0 | Vẽ lên canvas, blit, rounded/elevation |
| `storage.read` | 1<<1 | `read_file` / `read_file_part` |
| `storage.write.app` | 1<<2 | Ghi trong thư mục app |
| `input.receive` | 1<<3 | Nhận `on_input` |
| `media.read` | 1<<4 | Đọc media qua runtime |

App gọi `request_permission("...")`; runtime đối chiếu với manifest đã được
SDK validate. Import `qeaf_app_api_vN` là kiểm tra năng lực, không phải bind
địa chỉ — con trỏ bảng hàm chỉ đến từ `create()`.

## 6. CLI và biến môi trường

```sh
qeaf-run /opt/apps/<id>        # thư mục app đã cài
qeaf-run /tmp/Hello.qeapp      # unzip rồi chạy
qeaf-run /tmp/Hello.vqea       # bung payload .qeapp rồi chạy
./Hello.vqea-run               # bundle tự giải nén
qeaf-run                       # mặc định dùng thư mục hiện tại
```

- `QEAF_HEADLESS=1` — bỏ qua DRM/fbdev (dùng qua SSH khi launcher đang giữ
  display master).
- `QEAF_SNAPSHOT=/tmp/frame.ppm` — dump frame đầu ra PPM để so sánh pixel
  với host.

## 7. Cài đặt trên máy

`/usr/bin/qeaf-install <package>` (busybox `unzip`):

1. Giải nén gói; nếu không có `manifest.json` thì tìm `payload/*.qeapp`
   (hoặc `*.qeapp` ở gốc) và giải nén tiếp.
2. Đọc `id`, `name`, `entry` bằng `sed`; từ chối id chứa `/`, `..` hoặc bắt
   đầu bằng `.`.
3. Chép nội dung vào `/opt/apps/<id>`, kèm `fonts/` và `advanced/` nếu có
   trong `.vqea`.
4. Tạo `run.sh`:
   `exec /usr/bin/qeaf-run "$(cd "$(dirname "$0")" && pwd)"`.
5. Ghi `app.conf` (`NAME`, `EXEC=run.sh`, `ICON`) để launcher hiển thị.

Launcher coi thư mục `/opt/apps/*` là app; store cài `.tgz` bằng `tar`, còn
lại giao cho `qeaf-install`.

## 8. Công cụ build

| Công cụ | Việc |
|---|---|
| `tools/qeaf/build.sh` | Build `qeaf-run` static aarch64 (WSL, `aarch64-linux-gnu-gcc-12`), gồm `qeaf-run.c`, `qeaf_host.c`, `qen_loader.c`, `nova-ui.c` |
| `tools/qeaf/make-qen.py` | Compile `src/*.c` (arm64 GCC hoặc x86_64 GCC) và link bằng `qenlink.py` + `qen.build_module/validate` |
| `tools/qeaf/qeaf-bundle.py` | Đóng `.vqea-run` (ELF + tar.gz + footer `QEAFBNDL`) |
| `tools/qeaf/make_test_packages.py` | Sinh bộ test `hello.qeapp`, `hello.vqea`, `hello.vqea-run` |
| `tools/qeaf/test-host.sh` | Build runtime x86_64 + module mẫu, snapshot PNG để kiểm tra offline |
| `tools/qeaf/ppm2png.py` | Chuyển PPM (snapshot) sang PNG bằng stdlib |
| `tools/qeaf/gen_font.py` | Sinh `font8x8.h` từ font 5×7 của Homo-OS |
| SDK `compiler/qecompile.py` | Đóng gói `.qeapp`/`.vqea` release+debug từ project VQEAF |

Ví dụ:

```sh
# runtime cho máy
bash tools/qeaf/build.sh

# bộ gói test ARM64
python3 tools/qeaf/make_test_packages.py

# kiểm thử offline trên host x86_64
bash tools/qeaf/test-host.sh

# đóng gói app viết bằng SDK
python D:/desktop-webapps/VQEAFEngine/tmp/font-sdk-probe/compiler/qecompile.py \
       --config all --project <project-dir>
```

Biên dịch native của SDK dùng `zig cc` với target `x86_64-linux-gnu` /
`aarch64-linux-musl`, cờ
`-fPIC -ffreestanding -fno-stack-protector -fno-jump-tables -O2 -std=c11
-Wall -Wextra -Werror`; thêm `-mstrict-align` cho arm64 vì loader map theo
alignment thường (truy cập lệch alignment gây Data Abort DFSC=0x21).

## 9. Hạn chế

- Không hỗ trợ Unicode ngoài ASCII (glyph `?`).
- Không có libc/thread/heap hệ thống: app tự quản lý bộ nhớ tĩnh, runtime chỉ
  cấp canvas và file qua API.
- Giới hạn gói và in ấn như mục 1; vượt quá sẽ bị `qecompile.py` từ chối.
- DRM chỉ có một master: muốn chạy app thật khi launcher đang chạy phải dùng
  `QEAF_HEADLESS=1`, hoặc dừng launcher/recovery-ui để nhường display.
