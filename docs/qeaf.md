# QEAF runtime trên NovaLinux

`qeaf-run` chạy ứng dụng QEAF native (`.qen`) đã đóng gói bằng SDK
`D:\desktop-webapps\VQEAFEngine` (**VQEAF SDK 0.1.0**) trên violet: không libc,
không LVGL, không Android. Module ARM64 freestanding giao tiếp với runtime qua
bảng `qeaf_app_api_v14` (Bluetooth scan/RFCOMM do host mở, quyền `bt.use`),
`qeaf_app_api_v13` (HTTP/HTTPS + gRPC do host mở, quyền `net.internet`),
`qeaf_app_api_v12` (GPU, `gpu.use`), `qeaf_app_api_v11` (PCM audio,
`audio.playback`/`audio.capture`), `qeaf_app_api_v10` (system overlay,
`ui.overlay`), `qeaf_app_api_v9` (socket TCP/UDP do host mở, quyền
`net.internet`), `qeaf_app_api_v8` (dịch vụ OS dùng chung),
`qeaf_app_api_v7` (timer + storage), hoặc bảng v6/v2–v5 tương thích ngược.
Runtime chọn bảng theo `abi_version` của module (v2–v6 → v6, v7 → v7,
…, v14 → v14). Nhật ký theo phiên bản: [../CHANGELOG.md](../CHANGELOG.md).

Nguồn: `tools/qeaf/` (README gốc: `tools/qeaf/README.md`).
Thư viện SDK header-only được mirror từ VQEAFEngine: [qeaf-libraries.md](qeaf-libraries.md).

## 1. Định dạng gói `.vqg`

`QEAF Os` chỉ cài và chạy tệp **`.vqg`**. Định dạng chi tiết ở
[VQG_FORMAT.md](VQG_FORMAT.md). `.qeapp`, `.vqea`, `.vqea-run` và `.vqe` bị
`qeaf-install`, `qeaf-verify`, `qeaf-run`, `qeaf-preload`, `nova-app`,
Nova Files và launcher từ chối với `ERROR FORMAT_UNSUPPORTED ... .vqg`.

| Định dạng | Nội dung | Xử lý trên máy |
|---|---|---|
| `.vqg` | ZIP có ký: `manifest.json` (`format="qeapp"`, `format_version=2`, `runtime="native"`), module `.qen` (vd. `native/arm64/app.qen`), `assets/icon.rgba`, `SIGNATURE` HMAC-SHA256, tuỳ chọn `PUBLISHER.SIG` Ed25519 | `qeaf-install` cài vào `/opt/apps/<id>`; launcher chạy qua `run.sh` |

Giới hạn kích thước và kiểm tra khi cài/đóng gói:

- **Không có trần kích thước gói hay số entry ở OS.** `qeaf-install` không
  kiểm tra kích thước `.vqg`, số entry ZIP hay độ dài dung lượng; gói chỉ bị
  giới hạn bởi dung lượng còn trống của `/opt` (ext4). Staging giải nén nằm
  trên `/opt/state` (cùng filesystem với `/opt/apps`), không dùng `/tmp`
  tmpfs ~2.7 GiB, rồi `mv`/rename sang `/opt/apps/<id>`.
- SDK tạo gói có trần cứng chống zip-bomb **4 GiB** (`QEAPP_HARD_CEILING`),
  thực tế là không giới hạn với ứng dụng thông thường; có thể tự đặt ngân
  sách nhỏ hơn bằng `VQEAF_QEAPP_MAX_BYTES` / `VQEAF_QEAPP_MAX_ENTRIES`
  (`0` = không trần). Các giới hạn 512 KiB / 32 entry cũ đã bị loại bỏ.
- Loader `.qen` (`qen_loader.c`) **không còn trần 8 MiB**; `module_size` là
  trường `uint32` của header QEN1 (tối đa ~4 GiB) và chỉ kiểm tra cấu trúc,
  hash, section/import/export; bộ nhớ khả dụng là giới hạn thực tế.
- `read_file` của runtime **không còn trần 32 MiB**; chỉ giới hạn bởi RAM
  (malloc thất bại trả lỗi sạch). `write_file` ABI v7 vẫn tối đa 1 MiB theo
  hợp đồng ABI.
- Đường dẫn `entry` trong manifest phải là đường dẫn tương đối nằm trong gói
  (không `..`/bắt đầu bằng `/`); fallback `native/arm64/app.qen` nếu thiếu.
- `assets/icon.rgba` theo SDK: 64×64 BGRA = **16384 byte**.
- Tổng output `print` của app ≤ **511 byte** (SDK kiểm tra).
- `SIGNATURE` được SDK sinh (`package_signature`) và kiểm tra bằng
  `validate_package`.

### Manifest `.vqg` (format_version 2)

```json
{
  "format": "qeapp",
  "format_version": 2,
  "abi_version": 9,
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

## 2. Module `.qen`

Header cố định **64 byte, little-endian** (định nghĩa bởi SDK
`compiler/qen.py`, kiểm tra bởi `tools/qeaf/src/qen_loader.c`):

| Offset | Kích thước | Trường |
|---|---|---|
| 0 | 9 | magic `"QEAF-QEN1"` |
| 9 | 1 | module_version = 1 |
| 10 | 1 | abi_version (2–9) |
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
- Không có giới hạn kích thước module ở loader OS (trường `module_size` là
  `uint32`, tối đa ~4 GiB; `qen_loader.c` chỉ kiểm tra overflow/khớp file).
  Code vẫn phải PIC PC-relative (`-fPIC`), không có libc, không bảng nhảy
  (`-fno-jump-tables`). Compiler SDK `qen.py` cũng đã bỏ trần riêng 8 MiB
  (`MAX_MODULE_SIZE = 0xFFFFFFFF`), đồng bộ với OS.
- **Fixed image base `0x40000000`**: `qen_loader.c` map module tại đúng địa chỉ
  này; SDK `qenlink.py` (hằng `QEN_IMAGE_BASE = 0x40000000`) cộng base cho
  relocation `R_AARCH64_ABS64`/`R_X86_64_64` trong vùng **data** (bảng con trỏ
  dữ liệu) và từ chối ABS64 trong code. Nhờ vậy module có thể giữ bảng con trỏ
  tĩnh tới dữ liệu (DOOM WAD palette/state) mà không cần relocation runtime.

Loader map toàn bộ module bằng một `mmap` RWX, chép `code|rodata|data`, zero
`bss`, rồi `mprotect` phần code thành RX (kể cả khi code nhỏ hơn một page — bug
NX từng gặp trên host) và flush cache. `arch` được so với kiến trúc runtime
(`__aarch64__` = 1, `__x86_64__` = 2), sai thì từ chối.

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

### ABI v7

`qeaf_app_api_v7` giữ nguyên 15 field v6 và thêm, theo thứ tự:

```c
    int  (*write_file)(const char *path, const void *data, size_t size);
    int  (*list_dir)(const char *path, char *buffer, uint32_t capacity);
    int  (*remove_file)(const char *path);
    uint64_t (*now_ms)(void);
```

Module 2–6 nhận bảng v6 (để `create()` cũ thấy đúng `abi_version == 6`);
module 7 nhận bảng v7. Module v7 có thể export tuỳ chọn:

```c
int on_tick(void *handle, uint64_t now_ms, uint32_t dt_ms);
```

`qeaf-run` gọi `on_tick` khoảng 16 ms/lần; `dt_ms` bị kẹp. Storage ghi dưới
`<app-dir>/data/`: write/remove cần `storage.write.app`, list/read cần
`storage.read`; path `..`/absolute/bị chặn, write tối đa 1 MiB, temp+rename.
`qeaf-install` giữ `data/` khi cài lại. `QEAF_TEST_TICKS`/`QEAF_TICK_MS` chỉ
dùng cho test headless.

### ABI v8 — dịch vụ hệ thống dùng chung

`qeaf_app_api_v8` giữ nguyên 19 field v7 (bảng arm64 224 byte) và thêm 10 con
trỏ:

```c
    /* clipboard hệ thống dùng chung (TEXT/FILE/IMAGE/URI, tối đa 24 mục) */
    int  (*clip_set_text)(const char *utf8);
    int  (*clip_set_uri)(const char *uri);
    int  (*clip_set_file)(const char *sandbox_or_abs_path);
    int  (*clip_peek)(int want_kind, char *out, size_t cap);
    int  (*clip_count)(void);
    void (*clip_clear)(void);
    /* bàn phím hệ thống (IME overlay) */
    int  (*ime_request)(qeaf_ime_kind_t kind, const char *initial_utf8);
    int  (*ime_poll)(char *out, size_t cap);   /* 0 chờ, 1 xong, -1 huỷ/lỗi */
    void (*ime_cancel)(void);
    /* cỡ chữ hệ thống, 85..150 */
    int  (*font_scale_percent)(void);
```

- Module ABI 8 nhận bảng v8; ABI 7 nhận v7; ABI 2–6 vẫn nhận bảng v6.
- Clipboard đọc/ghi `/opt/state/clipboard.d` qua `nova-clipboard`
  (`clip_set_file` cần quyền `storage.read`); trả 0 thành công, -1 rỗng/lỗi;
  `clip_peek` trả kind > 0, 0 trống/không khớp, -1 lỗi. Cùng kho với
  Files/browser/launcher/shell và panel Clipboard của bàn phím hệ thống
  (`kb_clip_*` trong `nova-kb.c`).
- IME cần quyền `input.receive` và là **overlay cục bộ của `qeaf-run`**
  (`qeaf_host.c` + `qeaf-run.c`), vẽ bằng đúng `nova-kb` sau khung hình app;
  không dùng Unix socket `/run/nova-ime.sock` cho app QEAF. `ime_request/poll`
  với TEXT (Telex VI), NUMERIC (trang số), PASSWORD (không Telex/clipboard/log);
  `ime_poll` trả 0 chờ / 1 xong / -1 huỷ. Host headless trả `-1` khi request.
  Toolbar bàn phím có nút Clipboard mở lịch sử 24 mục và dán vào ô IME (chỉ
  TEXT). App không tự vẽ bàn phím — xem `docs/KEYBOARD.md` bên VQEAFEngine.
- `font_scale_percent` đọc `/opt/state/font_scale`, kẹp 85–150 (mặc định 100);
  app đọc một lần lúc khởi động và nhân mọi cỡ chữ. Đây là cài đặt font OS
  **duy nhất** mà ABI v8/v9 truyền xuống QEAF; `font_family`/`font_weight`/
  `font_italic` chỉ áp dụng cho native OS (`nv_text`/`nv_textw`, `shell_font`),
  `.qeapp` không đọc trực tiếp `/opt/state/font_*`. Xem `docs/fonts.md` và quy
  tắc font `font-no-pixel-prompt.md` (bên VQEAFEngine).
- Wrapper C: `framework/application_api/qeaf_os_services.h`; Rust:
  `ApiV8` trong `sdk/rust/src/api.rs`. Trên runtime v6/v7 wrapper suy giảm rõ
  ràng (`-1`/0/100%).
- `qeaf-sim.exe` (VQEAFEngine) hỗ trợ ABI v2–v9; trên NovaLinux kiểm thử v8
  bằng `qeaf-run-host` (`tools/qeaf/test-host.sh`) hoặc thiết bị thật.

### ABI v9 — kết nối internet (socket TCP/UDP do host mở)

`qeaf_app_api_v9` giữ nguyên 27 con trỏ của v8 (prefix byte-identical) và thêm
6 hàm, tổng bảng **272 byte** trên arm64:

```c
    int  (*net_resolve)(const char *host, char *out, size_t cap);
    int  (*net_open)(int kind, const char *host, uint16_t port);
    int  (*net_state)(int sock);
    int  (*net_send)(int sock, const void *data, size_t len);
    int  (*net_recv)(int sock, void *buffer, size_t cap);
    int  (*net_close)(int sock);
```

- Hằng số: `QEAF_NET_TCP = 1`, `QEAF_NET_UDP = 2`; trạng thái `CLOSED=0`,
  `CONNECTING=1`, `OPEN=2`; tối đa **8 socket** đồng thời mỗi app
  (`QEAF_NET_MAX_SOCKETS`), tối đa **1 MiB** mỗi lần send/recv
  (`QEAF_NET_MAX_IO`).
- Mã lỗi: `GENERIC=-1`, `PERM=-2`, `ARG=-3`, `LIMIT=-4`, `RESOLVE=-5`,
  `TIMEOUT=-6`, `REFUSED=-7`, `UNREACH=-8`, `AGAIN=-9`, `STATE=-10`,
  `CLOSED=-11`.
- Module ABI 9 nhận bảng v9; phải khai báo `"net.internet"` trong manifest
  (`QEAF_PERM_NET_INTERNET = 1u << 5`). Host kiểm tra quyền ở từng lời gọi
  (trừ `net_close` chỉ kiểm handle); thiếu quyền trả `-2`.
- Socket IPv4 TCP/UDP không chặn: `net_open` trả handle `1..8` ngay, TCP bắt
  đầu connect (`CONNECTING`, quá 10 s → `-6`), UDP `connect` datagram
  (`OPEN`). App thăm dò `net_state()` trong `on_tick`, gửi/nhận với
  `net_send`/`net_recv` và thử lại khi `-9` (`AGAIN`). `net_resolve` nhận
  IPv4 literal hoặc tên DNS (DNS qua resolver của host), ghi chuỗi IPv4 vào
  `out` (`cap >= 16`).
- Không có TLS/HTTPS, WebSocket, socket lắng nghe (server), IPv6, multicast/
  broadcast, raw packet, proxy hay quyền theo domain; app tự cài HTTP/1.1
  trên TCP nếu cần. Chi tiết đầy đủ: `VQEAFEngine/docs/ABI_V9.md`.
- Wrapper C: `qeaf_net.h` (`qeaf_net_resolve/open/state/send/recv/close`
  dùng `const qeaf_app_api_v6 *api`, kiểm `qeaf_api_v9(api)`); Rust:
  `ApiV9`/`ApiV9Raw` trong `sdk/rust/src/api.rs` (assert kích thước 272 byte).
- Kiểm thử: `tools/qeaf/test-host.sh` chạy probe
  `examples/abi9-internet-qeapp-native` với echo server loopback và biến thể
  không có `net.internet` (in `ABI9_OK`, `ABI9_PERMISSION_OK`).

Canvas và font:

- Canvas logic **720×1560**, RGB565; runtime phóng canvas lên XRGB8888 khi
  present. Vị trí/kích thước canvas trên panel do `qeaf_host_view_rect()` trong
  `qeaf_host.c` quyết định và được `qeaf-run.c` dùng chung cho mapping chạm:
  `ox = 0`, `oy = nv_status_height()` (24 dp), `vw = fb.w`, `vh = fb.h - oy`.
  Tức app phủ kín bề ngang và trải từ **ngay dưới thanh trạng thái xuống hết
  mép dưới** (không letterbox, không lề hai bên, không dải đen); hàng đầu của
  app không bị thanh trạng thái che. Tỉ lệ hơi nén dọc ~3 % so với 720×1560.
  Manifest có thể đặt `"orientation": "landscape"`: `qeaf-run` xoay display và
  cấp canvas logic **1560×720**; API v6 không đổi. `qeaf-run` đổi toạ độ chạm
  qua `nv_touch_map()` rồi map theo `qeaf_host_view_rect()` trước khi gửi
  `QEAF_INPUT_TOUCH`.
- `qeaf_host_present()` blit canvas vào đúng `qeaf_host_view_rect()` rồi vẽ
  status bar + home indicator (pill) lên trên như overlay của OS. Home pill
  nổi trên đáy app (app vẽ tới mép dưới), status bar không còn đè lên nội dung
  app. Trước đây canvas phủ kín cả vùng status bar nên tiêu đề/hàng đầu của
  app bị che (xem `CHANGELOG/2026-12-30.md`, mục 08:00 UTC+7).
- Glyph 8×8 raster chỉ là fallback kỹ thuật: `size_px` được làm tròn xuống bội
  số 8 (`scale = size_px / 8`), ký tự không phải ASCII vẽ thành `?`. App UI
  phải tự render font outline (`qeaf_fonts.h`/VQGraphies) và theo cỡ chữ OS;
  không thiết kế bằng font pixel/8×8 (xem `docs/fonts.md`,
  `font-no-pixel-prompt.md`).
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

### ABI v10–v14 (bảng runtime mới)

- **v10 system overlay** (`ui.overlay`): đã có trong `qeaf_host.c` (pill do OS vẽ).
- **v11 PCM audio**, **v12 GPU**: bảng có đủ slot và kiểm tra quyền từng call
  (`audio.playback`/`audio.capture`, `gpu.use`), nhưng `qeaf-run` chưa nối
  audio daemon hay đường job Turnip/KGSL nên call hợp lệ trả
  `QEAF_AUDIO_ERR_GENERIC` / `QEAF_GPU_ERR_GENERIC`.
- **v13 HTTP/HTTPS + gRPC** (`net.internet`): client thật trong
  `tools/qeaf/src/qeaf_httpgrpc.inc` — HTTP/1.1 qua socket + OpenSSL (TLS,
  redirect, chunked, header, giới hạn 1 MiB); gRPC unary qua TLS + HTTP/2
  (ALPN `h2`, HPACK, trailer `grpc-status`/`grpc-message`, map HTTP khác 200).
  Mỗi call chạy trên thread riêng, app poll trong `on_tick`.
- **v14 Bluetooth** (`bt.use`): `tools/qeaf/src/qeaf_bt.inc` — scan qua HCI thô
  (inquiry + LE scan, cửa sổ 6 s, không cần BlueZ/D-Bus), kết nối RFCOMM qua
  socket `AF_BLUETOOTH` với state machine không chặn. Không có adapter →
  `Bluetooth adapter unavailable` / `QEAF_BT_ERR_UNAVAILABLE`.
- `src/qeaf_services.inc` định nghĩa bảng v11–v14; `qen_loader.c` nhận ABI
  2–14; `qeaf-run.c` chọn bảng theo `abi_version`.
- Build aarch64 cần OpenSSL tĩnh aarch64 (`/root/build/qeaf-aarch64-openssl`,
  đổi bằng `QEAF_OPENSSL_DIR`); xem `tools/qeaf/README.md`.

### Thư viện SDK header-only (đồng bộ VQEAFEngine 0.1.0)

`tools/qeaf/include/` mirror **52 header** của VQEAFEngine (`framework/application_api`, `framework/render`, `libs/qeafjson`), gồm các thư viện mới `qeaf_web.h`/`qeaf_rest.h`/`qeaf_grpc.h`/`qeaf_bluetooth.h` (ABI v13/v14), `qeaf_audio.h`, `qeaf_aa.h`, `qeaf_container.h`, `qeaf_menu.h`, `qeaf_sfx.h`, `qeaf_shore.h`, `qeaf_fps.h`, `qeaf_date_picker.h`, `qeaf_time_picker.h`, `qeaf_design_materials.h`, `qeaf_audiofy.h`, `qeaf_cellular.h`, `qeaf_visual_feedback.h`, `qeaf_haptic.h`, `qeaf_permissions.h`, `qeaf_volume.h`, `qeaf_fonts.h`, `qeaf_render.h`/`backend_soft.h`/`backend_gpu.h`, `qeaf_json.h`, `qeaf_download_pill.h`, `qeaf_moments.h`, `qeaf_motion.h`, `qeaf_responsive.h` và các thư viện UI/media/game SDK. Đây là header-only C11 freestanding biên dịch thẳng vào `.qen`. ABI OS nay là v2–v14. Chưa có vibrator/audio sink/modem/telephony nên haptic/audiofy/cellular chỉ là model + emitter/hook, backend GPU trả `QEAF_RENDER_UNSUPPORTED`; `qeaf_fonts.h` cho app tự render TTF còn `qeaf-run` vẫn dùng glyph 8×8 ASCII. Chi tiết từng thư viện, giới hạn và cách kiểm tra: [qeaf-libraries.md](qeaf-libraries.md).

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
| `net.internet` | 1<<5 | `net_resolve/open/state/send/recv` (ABI v9, socket IPv4 TCP/UDP) |

App gọi `request_permission("...")`; runtime đối chiếu với manifest đã được
SDK validate. Import `qeaf_app_api_vN` là kiểm tra năng lực, không phải bind
địa chỉ — con trỏ bảng hàm chỉ đến từ `create()`.

## 6. Quy trình khởi chạy: từ chạm icon đến khung hình QEAPP

NovaLinux **không phải Android**: không có Binder, System Server, ATMS,
Zygote, ART/DEX hay SurfaceFlinger. Mỗi app là **một tiến trình Linux riêng**
do launcher `fork/exec`; không compositor, chỉ một app toàn màn hình giữ DRM
master. "Intent MAIN/LAUNCHER" ở đây tương đương một dòng `app.conf` +
`run.sh`, và **không có bytecode**: `.qen` là **mã máy ARM64 native** do
VQEAF SDK biên dịch (`zig cc -ffreestanding -fPIC`), `qeaf-run` map thẳng
vào bộ nhớ rồi gọi export — không có máy ảo/trình thông dịch.

Đối chiếu với mô tả kiểu Android:

| Android (mô tả tham khảo) | NovaLinux / QEAF |
|---|---|
| Launcher gửi `Intent` qua Binder tới System Server | Launcher đọc `/opt/apps/<id>/app.conf`, kiểm tra `EXEC` rồi `fork/exec` |
| ActivityTaskManagerService (ATMS) điều phối | `launch_app()` + `run_program()` trong Nova Shell (`launcher.c`) |
| PackageManager đọc APK/manifest | `qeaf-install` ghi `app.conf`; `qeaf-run` đọc `manifest.json` |
| Zygote fork tiến trình app | `fork()` + `setsid()` + `execl(run.sh)`; tiến trình mới, không VM ấm |
| DEX/ART nạp bytecode | `.qen` native: `qen_load()` kiểm tra + `mmap` |
| Activity lifecycle `onCreate/onStart` | export `create` / `start` (bảng `qeaf_app_api_v6`) |
| SurfaceFlinger / WindowManager | Không có; app tự vẽ DRM/KMS toàn màn hình |
| InputDispatcher | `qeaf-run` tự đọc `/dev/input/event*` |

Các bước:

1. **Chạm icon** — Home/dock/Recents hit-test gọi `launch_app(i)`:
   `recent_push()`, hiệu ứng mở app, rồi `run_program(path, NULL, dir)`.
   `path` là `EXEC` trong `app.conf` (thường `run.sh`), `dir` là
   `/opt/apps/<id>`.
2. **Nhường màn hình** — `run_program()` gọi `nv_ui_release()`: drop DRM
   master, unmap framebuffer, đóng evdev. Từ đây app sở hữu display.
3. **Tiến trình riêng** — launcher `fork()`; con `setsid()`, `chdir(dir)`,
   `execl(path, ...)`; cha `waitpid()`. `run.sh` do `qeaf-install` sinh chạy
   `exec /usr/bin/qeaf-run "$PWD"`, nên PID của `qeaf-run` thay thế shell.
4. **Chuẩn bị gói** — `qeaf-run <dir>` đọc `manifest.json`, lấy `entry`
   (mặc định `native/arm64/app.qen`). Với gói rời: `.qeapp`/`.vqea` được
   `unzip` vào `/tmp/qeaf-pkg.<pid>`; `.vqea` kiểm size/SHA-256 payload theo
   `manifest.vqea.json`; `.vqea-run` bỏ footer `QEAFBNDL` và giải nén vào
   `/tmp/qeaf-bundle.<pid>`.
5. **Quyền** — `qeaf_host_permissions()` đọc mảng `permissions` trong
   manifest thành bitmask (`ui.display`, `storage.read`, ...). API runtime
   nào thiếu bit thì trả lỗi; đường dẫn `storage.*` bị sandbox trong thư mục
   app (`..` và đường dẫn tuyệt đối bị từ chối).
6. **Nạp module** — `qen_load()` kiểm header 64 byte: magic `QEAF-QEN1`,
   module_version 1, ABI 2–9, `arch = arm64`, kích thước section (kiểm
   overflow 64-bit, không có trần 8 MiB), FNV-1a32 payload, bảng
   imports/exports; bắt buộc import đúng `qeaf_app_api_vN`. Loader `mmap`
   RWX, copy `code|rodata|data`, zero `bss`, flush icache, `mprotect` phần
   code thành RX, rồi tra export `create`, `start`, `stop`, `destroy`,
   `on_input`.
7. **Nhận display** — nếu không đặt `QEAF_HEADLESS`, `nv_ui_init()` mở
   `/dev/dri/card0`, modeset, đọc `/opt/state/rotation`, mở evdev; launcher
   đã nhả master nên không tranh chấp.
8. **Tạo app** — `create()` nhận bảng khớp ABI (v6 cho v2–v6, v7, v8 hoặc v9)
   và trả handle; `start(handle)` dựng frame đầu; `qeaf_host_present()` scale
   canvas 720×1560 sang XRGB8888 trong `qeaf_host_view_rect()` (dưới thanh
   trạng thái, kín ngang) rồi `nv_present()` page-flip.
9. **Vòng sự kiện** — `select()` trên evdev; toạ độ thô được map qua rotation
   và full-bleed rồi gửi `on_input`; app đặt `dirty` thì present. Cử chỉ biên
   do NovaGesture xử lý: cạnh trái/phải phát `KEY_BACK` cho app; vuốt đáy
   nhanh hoặc giữ yên 350 ms `SIGSTOP` app và handoff `home`/`recents` (giữ
   nguyên tiến trình/trạng thái); cạnh trên handoff `control` với backdrop để
   shell mở Control Center overlay; nút nguồn thoát app.
10. **Kết thúc** — `stop()`/`destroy()`, `qen_unload()` munmap,
    `nv_ui_release()`, tiến trình thoát; `waitpid()` ở launcher trả về,
    launcher `scan_apps()`, `nv_ui_init()` lấy lại master, `layout_init()`,
    áp lại đèn nền và về Home (hoặc Recents nếu app ghi
    `/opt/state/after_app`).

App chạy trong tiến trình riêng nên crash không làm sập launcher. Module không
có libc/thread/heap hệ thống và chỉ giao tiếp qua bảng hàm runtime; lớp quyền
là kiểm tra ở mức API của runtime, không phải sandbox kernel (module native
vẫn là mã máy chạy trong tiến trình đó).

## 7. CLI và biến môi trường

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

## 8. Cài đặt trên máy

`/usr/bin/qeaf-install <package>` (Android-style: verify trước, giải nén sau) —
chỉ nhận `.vqg` (đuôi khác trả `ERROR FORMAT_UNSUPPORTED`):

1. `STAGE verify`: gọi `/usr/bin/qeaf-verify <package>`. Verifier C kiểm:
   ZIP an toàn (không traversal/`..`/backslash/thư mục thô/symlink/entry trùng/
   entry mã hóa/ZIP64); `SIGNATURE` HMAC-SHA256 bắt buộc; `PUBLISHER.SIG`
   Ed25519 nếu có (fingerprint/key_id khớp public key); layout `.qen`, magic,
   ABI khớp manifest, arch arm64, hash FNV, import đúng bảng ABI, export đủ
   `create/start/stop/destroy`.
2. `STAGE structure`: gói sai kiến trúc (ví dụ module `x86_64`) bị từ chối ngay
   `ERROR ARCH_UNSUPPORTED ...`; chữ ký thiếu/sai → `SIGNATURE_MISSING`/
   `SIGNATURE_INVALID`/`PUBLISHER_SIGNATURE_INVALID`; manifest/icon/module sai →
   `MANIFEST_INVALID`/`ICON_*`/`MODULE_INVALID`/`ABI_UNSUPPORTED`. Không có
   thay đổi nào trên `/opt/apps` nếu verify/policy thất bại.
3. Policy cập nhật kiểu Android: metadata ẩn `/opt/apps/<id>/.qeaf-install` lưu
   publisher fingerprint/version/signature/quyền/ABI/hash; cập nhật phải cùng
   publisher fingerprint (`SIGNATURE_MISMATCH`) và không hạ version
   (`VERSION_DOWNGRADE`, trừ `--allow-downgrade`). App cài từ ảnh
   (`QEAF_INSTALLER=preload`) có thêm `system=1` (ứng dụng hệ thống).
4. `STAGE extract`: giải nén vào staging ext4 `/opt/state/.qeaf-inst.<pid>`
   (fallback `/tmp`); `STAGE register`: `run.sh`, `app.conf` và `.qeaf-install`;
   `STAGE finalize`: swap rename vào
   `/opt/apps/<id>`, giữ `data/` cũ, rollback nếu lỗi, in `INSTALL-OK <id>`.

Lỗi trả về dạng `ERROR <CODE> <message>`; Files hiển thị **màn hình lỗi** (mã
lỗi, thông báo, nút Đóng/Thử lại) và màn hình thành công khi xong; Browser cài
bất đồng bộ từ Downloads và cũng có màn hình lỗi/tiến trình riêng. `--verify-only`
để chỉ xác minh. Danh sách publisher tin cậy hiển thị (tuỳ chọn):
`/opt/state/qeaf/trusted_publishers` (mỗi dòng `<fingerprint> <tên>`).

Lưu ý bảo mật: máy **xác thực chữ ký số** (HMAC-SHA256 + Ed25519) trước khi
giải nén, không mã hóa payload `.vqg` — cùng mô hình APK của Android. HMAC
dùng khoá phát triển công khai nên chỉ chống sửa tay; Ed25519
(`VQEAF_PUBLISHER_KEY`) xác thực danh tính nhà phát hành. SDK/IDE (`qeaf
validate --device`) mirror các kiểm tra này để bắt lỗi trước khi cài.

Thumbnail icon của `.vqg` trong Files cũng không bị giới hạn 32 MiB
(stream `unzip -p` icon; chỉ thumbnail ảnh trực tiếp giữ guard 32 MiB).

Launcher coi thư mục `/opt/apps/*` là app; store cài `.tgz` bằng `tar`, còn
lại giao cho `qeaf-install`.

### Ứng dụng mặc định (preload)

Ảnh rootfs mang sẵn các app mặc định trong `/usr/share/qeaf/preload/*.vqg`
(hiện có `vqeaf-store.vqg` → `org.vqeaf.store`). `init` chạy
`/usr/bin/qeaf-preload` mỗi lần boot trước khi shell khởi động: gói chưa có
hoặc cũ hơn ảnh thì cài/cập nhật bằng `qeaf-install` (cùng đường verify chữ
ký + policy cập nhật), bản đã cài mới hơn thì giữ nguyên, thư mục thiếu
metadata thì cài lại; bản đúng version nhưng thiếu `system=1` (cài tay/portable
từ trước) thì cài lại từ ảnh để ghi `installer=preload` + `system=1`, còn bản
đã cài mới hơn thiếu `system=1` thì được bổ sung dòng này. Marker
`/opt/state/preload/<id>` đánh dấu app hệ thống: `shell_app_is_system()`
(`tools/shell/shell_core.c`) dùng marker này để ẩn "Gỡ cài đặt" (menu
long-press và trang Thông tin ứng dụng, nguồn "Hệ thống"); xoá thư mục app thì
lần boot sau được cài lại. Test: `tools/qeaf/test-preload.sh` (10 case). Chi
tiết: `docs/novalinux.md` §4.1.

Bản VQEAF Store 2026-12-19 (preload, sha256 `caa43904…`, thêm quyền
`storage.read`) đọc địa chỉ dịch vụ từ `assets/store.conf` /
`data/store.json`, kiểm tra `GET /health` (timeout 2,5 s), hiển thị địa chỉ +
mã lỗi (`refused`, `timeout`, `bad-response`, `config`) + nút **Thử lại**.
Dịch vụ Python vẫn chạy trên PC (`catalog_server.py --host 0.0.0.0`) và app
trỏ tới IP LAN của PC; không có Python 3 trong ảnh Alpine. Chi tiết:
`VQEAFEngine/examples/VQEAFStore/README.md`.

## 9. Công cụ build

| Công cụ | Việc |
|---|---|
| `tools/qeaf/build.sh` | Build `qeaf-run` static aarch64 (WSL, `aarch64-linux-gnu-gcc-12`), gồm `qeaf-run.c`, `qeaf_host.c` (+ `qeaf_services.inc`/`qeaf_httpgrpc.inc`/`qeaf_bt.inc`), `qen_loader.c`, `nova-ui.c`; cần OpenSSL tĩnh aarch64 (`QEAF_OPENSSL_DIR`, mặc định `/root/build/qeaf-aarch64-openssl`) |
| `tools/qeaf/make-qen.py` | Compile `src/*.c` (arm64 GCC hoặc x86_64 GCC) và link bằng `qenlink.py` + `qen.build_module/validate` |
| `tools/qeaf/qeaf-bundle.py` | Đóng `.vqea-run` (ELF + tar.gz + footer `QEAFBNDL`) |
| `tools/qeaf/make_test_packages.py` | Sinh bộ test `hello.qeapp`, `hello.vqea`, `hello.vqea-run` |
| `tools/qeaf/test-host.sh` | Build runtime x86_64 + module mẫu, snapshot PNG để kiểm tra offline |
| `tools/qeaf/check-headers.sh` | Đối chiếu 52 header mirror với VQEAFEngine byte-for-byte và compile thử freestanding x86_64 + arm64 |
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

# kiểm tra mirror + compile header SDK
bash tools/qeaf/check-headers.sh

# đóng gói app viết bằng SDK
python D:/desktop-webapps/VQEAFEngine/tmp/font-sdk-probe/compiler/qecompile.py \
       --config all --project <project-dir>
```

Biên dịch native của SDK dùng `zig cc` với target `x86_64-linux-gnu` /
`aarch64-linux-musl`, cờ
`-fPIC -ffreestanding -fno-stack-protector -fno-jump-tables -O2 -std=c11
-Wall -Wextra -Werror`; thêm `-mstrict-align` cho arm64 vì loader map theo
alignment thường (truy cập lệch alignment gây Data Abort DFSC=0x21).

## 10. Hạn chế

- Không hỗ trợ Unicode ngoài ASCII (glyph `?`).
- Không có libc/thread/heap hệ thống: app tự quản lý bộ nhớ tĩnh, runtime chỉ
  cấp canvas và file qua API.
- Gói/ module không bị OS giới hạn kích thước hay số entry: chỉ giới hạn bởi
  dung lượng trống `/opt`, trường `uint32` của QEN1 (~4 GiB) và RAM khi nạp;
  SDK có thể áp ngân sách tùy chọn (`VQEAF_QEAPP_MAX_BYTES`/`MAX_ENTRIES`).
  Compiler SDK `qen.py` cũng đã bỏ trần 8 MiB (đồng bộ `uint32`); output
  `print` vẫn ≤ 511 byte theo SDK.
- DRM chỉ có một master: launcher nhả master trước khi `fork/exec` và lấy
  lại sau khi app thoát (mục 6), nên app chạy bình thường khi mở từ icon.
  `QEAF_HEADLESS=1` chỉ dành cho chạy song song qua SSH khi launcher vẫn giữ
  display; đừng chạy hai app/QEAF cùng lúc vì sẽ tranh master.
