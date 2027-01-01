# Định dạng gói `.vqg`

`.vqg` là **định dạng gói duy nhất** của VQEAFEngine/QEAF OS. Đây là tệp ZIP
đã ký mà bộ cài `nova-package` trên QEAF OS cài trực tiếp và `qeaf-sim` chạy
bản `x86_64`. Các định dạng cũ `.qeapp` và `.vqea` đã bị loại bỏ khỏi quy
trình phát hành; SDK chỉ còn đọc `.vqg` cũ để tương thích và chuyển sang
`.vqg` bằng `qeaf vqg`.

## Bố cục ZIP

Gói là một tệp ZIP chuẩn, các entry mã hóa `ZIP_STORED` (không nén), tên entry
là đường dẫn POSIX tương đối và được sắp xếp theo tên:

```text
manifest.json                 # format="qeapp", format_version=2, runtime="native"
native/<arch>/app.qen        # module QEN1 đã biên dịch cho arm64 hoặc x86_64
assets/icon.rgba             # biểu tượng 64x64 BGRA (16384 byte)
SIGNATURE                     # HMAC-SHA256 dạng 64 ký tự hex thường
PUBLISHER.SIG                # tùy chọn — chữ ký Ed25519 của nhà phát hành
```

`..`, đường dẫn tuyệt đối và dấu `\` bị từ chối; mỗi entry phải duy nhất và
không được mã hóa. Trần gói mặc định là 512 KiB / 32 entry khi cài trên thiết
bị; SDK desktop nới trần bằng biến `VQEAF_QEAPP_MAX_*` khi build.

## Manifest

- `format`: phải là `"qeapp"`.
- `format_version`: `2` (native).
- `runtime`: `"native"`.
- `abi_version`: số nguyên trong khoảng **2..11** và phải khớp ABI khai báo
  trong header module `.qen` (`qeaf_app_api_v<abi>`). ABI 12 bị
  `nova-package` từ chối (`ABI_UNSUPPORTED`).
- `architecture`: danh sách kiến trúc; `["arm64"]` cho điện thoại LinuxViolet,
  `["x86_64"]` cho simulator host. `entry` phải khớp thư mục kiến trúc.
- `entry`: đường dẫn module, ví dụ `native/arm64/app.qen`.
- `icon`: phải là `assets/icon.rgba`.

## Chữ ký

- **`SIGNATURE`** — HMAC-SHA256 trên toàn bộ entry trừ chính `SIGNATURE`, theo
  thứ tự tên. Đây là khóa phát triển nhằm phát hiện sửa gói, **không phải**
  xác thực nhà phát hành. `qeaf validate` và `qeaf-verify` trên LinuxViolet bắt
  buộc entry này.
- **`PUBLISHER.SIG`** — chữ ký Ed25519 của nhà phát hành trên digest gói. Tạo
  khóa bằng `qeaf publisher init`, gắn khi build bằng biến `VQEAF_PUBLISHER_KEY`
  hoặc `qeaf sign <gói> --key <publisher.key>`. Khi có mặt, chữ ký phải hợp lệ;
  `qeaf trust` quản lý danh sách khóa tin cậy, và `qeaf-verify` trên LinuxViolet
  lưu fingerprint cùng áp chính sách cập nhật kiểu Android.

## Lệnh

```powershell
# Build gói arm64 cài được trên QEAF OS
python sdk\cli\qeaf.py build MyApp --config release

# Kiểm tra toàn bộ hợp đồng cài đặt của gói
python sdk\cli\qeaf.py validate MyApp\build\releases\my-app.vqg --device violet

# Xem manifest và header module
python sdk\cli\qeaf.py inspect MyApp\build\releases\my-app.vqg

# Chuyển một .qeapp cũ sang .vqg (payload và chữ ký giữ nguyên)
python sdk\cli\qeaf.py vqg old\legacy.qeapp --output MyApp\build\releases\my-app.vqg
```

Cài trên điện thoại: chép tệp `.vqg` sang máy rồi chạm trong **Nova Files**,
hoặc dùng `nova-package install <tệp>.vqg` trên LinuxViolet. Chạy thử trên
host: build `--target x86_64` rồi `python sdk\cli\qeaf.py simulate
MyApp\build\releases\my-app-x86_64.vqg`.
