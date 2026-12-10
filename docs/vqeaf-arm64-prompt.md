# Prompt: sửa link arm64 / GOT relocation cho VQEAFEngine

Bạn đang làm việc trong kho mã **VQEAFEngine** (IDE + SDK QEAF cho app native
`.qeapp`, ABI v6). Nhiệm vụ: **làm cho build native arm64 chạy được**, để các
`.qeapp` arm64 cài và chạy được trên thiết bị NovaLinux (Redmi Note 7 Pro,
aarch64).

## Môi trường

- Repo: `D:\desktop-webapps\VQEAFEngine`
- Python: `D:\desktop-webapps\VQEAFEngine\.venv\Scripts\python.exe`
- Zig 0.13: `C:\Users\doxuanhop\AppData\Local\VQEAFEngine\toolchain\zig-0.13.0\zig.exe`
  (`qeaf.py toolchain status`)
- SDK CLI: `sdk/cli/qeaf.py`; compiler: `sdk/compiler/qecompile.py`;
  linker: `sdk/compiler/qenlink.py`; format module: `sdk/compiler/qen.py`.
- Header ABI: `framework/application_api/` (`qeaf_api.h`, `qeaf_native_abi.h`,
  `qeaf_material.h`, `qeaf_game.h`).

## Lỗi hiện tại

Project mẫu: `examples/productlist-qeapp` (src: `main.c`, `ui_design.c`).

Tái hiện: đổi `manifest.json` sang arm64 (`"architecture": ["arm64"]`,
`"entry": "native/arm64/app.qen"`) rồi:

```
.venv\Scripts\python.exe sdk\cli\qeaf.py build D:\os-system\LinuxViolet\out\productlist-arm64 --config release
```

Kết quả:

```
ERROR: aarch64 relocation type 311 is not position-independent (absolute/GOT); use -fPIC freestanding code
```

(311 = `R_AARCH64_ADR_GOT_PAGE`; ném ra từ `qenlink.py`, hàm `_apply_aarch64`.)

## Bằng chứng đã điều tra

- Biên dịch thủ công `src/main.c` và `src/ui_design.c` bằng đúng lệnh zig của
  `qecompile.compile_native` (`-target aarch64-linux-musl -fPIC -ffreestanding
  -fno-stack-protector -fno-jump-tables -mstrict-align -O2 -std=c11`), rồi
  `aarch64-linux-gnu-readelf -r`:
  - `main_arm64.o`: `R_AARCH64_ADR_GOT_PAGE` → `vqeaf_cart_count`
  - `ui_design_arm64.o`: `R_AARCH64_ADR_GOT_PAGE` → `vqeaf_cart_count`
- `vqeaf_cart_count` là biến toàn cục khai báo ở một translation unit và được
  tham chiếu từ TU khác với visibility mặc định → dưới `-fPIC`, GCC/LLVM phát
  sinh truy cập qua GOT.
- Bản x86_64 build bình thường (đã có `build/releases/productlist-qeapp.qeapp`).

## Mục tiêu (chọn một hoặc cả hai, miễn đạt tiêu chí)

1. **Hỗ trợ GOT trong `qenlink.py`**: xử lý
   `R_AARCH64_ADR_GOT_PAGE` + `R_AARCH64_LD64_GOT_LO12_NC` (và các relocation GOT
   đi kèm), dựng bảng GOT trong module `.qen` (section mới hoặc gộp vào
   `data`), và giữ tính PIC mà loader hiện tại (`tools/qeaf/src/qen_loader.c`
   phía OS) map được **không cần sửa loader** nếu có thể.
2. **Tránh sinh GOT ở phía compiler**: đảm bảo symbol nội bộ module không bị
   preempt (ví dụ `-fvisibility=hidden` ở cả khai báo lẫn định nghĩa, hoặc
   `__attribute__((visibility("hidden")))`, hoặc cờ `-fno-semantic-interposition`
   phù hợp với aarch64), và ghi ràng buộc này vào tài liệu SDK + template để
   app sau không tái phạm.

## Ràng buộc

- ABI v6 của `qeaf_native_abi.h` là **đóng băng**: không đổi layout/trường.
- Không sửa API hệ điều hành ở phía thiết bị trừ khi thật sự cần (nếu cần, nêu rõ
  lý do và giữ tương thích).
- Build x86_64 và simulator hiện tại **không được hồi quy**.
- Không dựa vào Android/APK; đây là Linux native thuần.

## Tiêu chí chấp nhận

1. `qeaf.py build <project> --config release` với `architecture: ["arm64"]`
   thành công, tạo `.qeapp` có `native/arm64/app.qen` hợp lệ
   (`qen.validate_module(..., "arm64")` pass).
2. Cùng project build x86_64 vẫn ra module chạy được trên simulator
   (`qeaf.py simulate` hoặc `preview`).
3. `.qeapp` arm64 **cài và chạy được trên máy thật** NovaLinux:
   - Kết nối USB tới điện thoại: `192.168.42.1`, user `root`, mật khẩu
     `novalinux`; từ PC dùng
     `D:\Program\Python\python.exe D:\os-system\LinuxViolet\tools\ssh-exec.py run "<cmd>"`.
   - Trên máy: `/usr/bin/qeaf-install /tmp/<gói>.qeapp` → `INSTALL-OK <id>`
   - `/usr/bin/qeaf-run /opt/apps/<id>` (hoặc `QEAF_HEADLESS=1` để test qua SSH
     khi launcher đang giữ màn hình) phải nạp module, in ra `abi=6`,
     `start() = 0`, không có lỗi `load failed`.
   - Ghi lại output thật làm bằng chứng (không đoán).
4. Thêm test hồi quy trong `product/vqeafengine/test_sdk.py` (hoặc tương
   đương) cho trường hợp biến toàn cục liên-TU để không tái phát.
5. Cập nhật tài liệu: `docs/` (build target arm64, ràng buộc GOT nếu chọn hướng 2),
   và `README`.

## Ghi chú kỹ thuật

- Loader phía OS map `code|rodata|data|bss` theo header 64 byte; nếu cần thêm
  section GOT, phải nằm trong `data`/`rodata` để loader hiện tại xử lý được.
- Module không có libc: giữ `-ffreestanding`, không kéo thêm phụ thuộc.
- Kiểm tra bằng `aarch64-linux-gnu-readelf -r <object>` để thấy relocation
  trước/sau khi sửa (mọi GOT relocation phải được xử lý hoặc biến mất).
