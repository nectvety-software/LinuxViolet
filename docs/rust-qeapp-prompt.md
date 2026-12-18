# Prompt: tích hợp Rust vào đường build QEAPP của NovaLinux

Prompt tự chứa để giao cho agent. Mục tiêu: **app QEAPP viết bằng Rust build
ra `.qeapp` arm64, cài và chạy thật trên violet, cùng một đường ống với app C**
— không có nhánh đặc biệt, không có bước làm tay.

---

## Vai trò và phạm vi

Bạn làm việc trong **hai** kho:

| Kho | Vai trò |
|---|---|
| `D:\os-system\LinuxViolet` | hệ điều hành: runtime `qeaf-run`, loader `.qen`, `qeaf-install`, launcher, script build |
| `D:\desktop-webapps\VQEAFEngine` | SDK: compiler, linker, định dạng `.qen`, toolchain Rust (`qenrust.py`) |

Được sửa cả hai. Ưu tiên sửa **`LinuxViolet`**; chỉ chạm `VQEAFEngine` khi
thật sự cần (nêu rõ lý do trong báo cáo).

## Môi trường

```
WSL          : aarch64-linux-gnu-gcc-12 cho module arm64
Python (PC)  : D:\Program\Python\python.exe
Python (SDK) : D:\desktop-webapps\VQEAFEngine\.venv\Scripts\python.exe
rustc        : 1.100.1 tại C:\Users\doxuanhop\.cargo\bin\rustc
Target đã có : aarch64-unknown-none, x86_64-unknown-none   (đã cài, không cần rustup thêm)
Thiết bị     : Redmi Note 7 Pro, SSH root@192.168.42.1, mật khẩu novalinux
Gọi lệnh máy : D:\Program\Python\python.exe D:\os-system\LinuxViolet\tools\ssh-exec.py run "<cmd>"
```

## Trạng thái hiện tại (đã đo, không phải giả định)

Đã có và đang chạy:

- `tools/qeaf/src/qen_loader.c` — loader `.qen` hoàn chỉnh: kiểm magic
  `QEAF-QEN1`, header 64 byte, `abi 2..6`, `arch`, FNV-1a payload, imports
  phải đúng `qeaf_app_api_v6`, exports phải có `create`. Map
  `code|rodata|data|bss` bằng một `mmap` RWX rồi `mprotect` code thành RX.
- `tools/qeaf/src/qeaf_host.c` — canvas 720×1560 RGB565, bảng ABI v6, present
  1.5× ra 1080×2340 XRGB8888.
- `rootfs-overlay/usr/bin/qeaf-install` — cài `.qeapp`/`.vqea` vào
  `/opt/apps/<id>`, sinh `run.sh` + `app.conf`. **Không quan tâm ngôn ngữ**,
  chỉ quan tâm có `manifest.json` và `entry` trỏ tới file tồn tại.
- `build/make_rootfs.sh:146-148` — build `qeaf-run` + cài `qeaf-install` vào
  initramfs.
- SDK `sdk/compiler/qenrust.py:43` — `compile_rust(qen, qenlink, sdk, project,
  arch, entry, abi_version=6, mode="release", sdk_source=None)` dùng `rustc
  --emit=obj --target aarch64-unknown-none`, wrapper `lib.rs` để gộp crate SDK
  + app, rồi `qenlink.link_objects`.
- `sdk/templates/hello-qeapp-rust/` — mẫu Rust freestanding, `manifest.json`
  đã khai `"entry": "native/arm64/app.qen"`, `"abi_version": 6`.

**Đã kiểm chứng trong quá trình viết prompt này:** gọi trực tiếp
`compile_rust(..., arch='arm64', ...)` cho mẫu trên → link thành công,
module 1655 byte, `validate_module` pass. Vậy đường Rust arm64 **khả thi**;
vấn đề còn lại thuần là **nối dây**, không phải nghiên cứu.

## Khoảng trống phải lấp

1. **`tools/qeaf/make-qen.py:43` chỉ glob `*.c`**
   `sources = sorted(src_dir.rglob("*.c"))`, và `:44` `raise SystemExit("no C
   sources under %s")`. Một thư mục `src/*.rs` lập tức bị từ chối. Đây là
   chỗ chặn số một. Cần thêm nhánh Rust (auto-detect `src/main.rs` hoặc cờ
   `--lang rust`), gọi `qenrust.compile_rust` thay vì chuỗi gcc thủ công.

2. **`compile_rust` không tự tìm được SDK khi thiếu tham số**
   `qenrust.py:60-61` suy ra `sdk_source` từ `Path(sdk.__file__)`. Truyền
   `sdk=None` → `AttributeError: 'NoneType' object has no attribute
   '__file__'`. `make-qen.py` phải truyền `sdk_source` tường minh.

3. **Đường dẫn SDK bị hardcode**
   `make-qen.py:22` là `/mnt/d/desktop-webapps/VQEAFEngine/sdk/compiler`.
   Đổi máy/đổi ổ là chết. Cho phép ghi đè bằng env (`QEAF_SDK`), giữ giá trị
   cũ làm mặc định.

4. **Không có app Rust nào do repo này build**
   `docs/PROJECT_AUDIT.md:42` ghi `/opt/apps/org.vqeaf.rustv6` từng có trên
   máy, nhưng **không có source, script hay bản ghi build nào trong repo**.
   Di sản không tái lập được. Cần một mục tiêu build Rust duy trì được trong
   repo (dùng lại `sdk/templates/hello-qeapp-rust`, vendored như mẫu C) để
   lần sau còn đường chạy lại.

5. **`test-host.sh` không có nhánh Rust**
   Script chỉ build mẫu C (`$TEMPLATE=template_qeapp_native`, gọi
   `make-qen.py ... --arch x86_64`). Không có cách kiểm Rust offline trên
   host, nên mọi lỗi Rust đều phải phát hiện trên điện thoại. Target
   `x86_64-unknown-none` đã cài sẵn, nên nhánh này làm được ngay.

6. **Tài liệu không nhắc Rust**
   `docs/qeaf.md` §8 (bảng công cụ build) không có dòng Rust;
   `docs/BUILD_SYSTEM.md` không liệt `rustc` là yêu cầu. Người sau đọc sẽ
   không biết đường này tồn tại.

7. **Không có test nào ghim Rust**
   Trong `LinuxViolet` không có test. Trong `VQEAFEngine`,
   `product/vqeafengine/test_sdk.py` chỉ có 4 test **so sánh file manifest**
   giữa hai template (`test_c_and_rust_templates_agree_on_the_abi`,
   `test_ide_rust_template_matches_the_sdk_one`,
   `test_ide_rust_template_declares_its_language`,
   `test_ide_rust_template_has_no_c_design_output`) — **không test nào link
   Rust arm64 thật**. Một hồi quy ở `qenlink` hoặc `qenrust` sẽ không bị bắt.

## Việc phải làm

1. Thêm nhánh Rust vào `make-qen.py` (ưu tiên auto-detect: có
   `src/main.rs` và không có `src/*.c` → Rust). Giữ nguyên hành vi C.
2. Cho `make-qen.py` dò SDK qua env, báo lỗi rõ ràng nếu không thấy.
3. Thêm mục tiêu Rust vào `test-host.sh` (x86_64, chạy headless, snapshot
   PPM → PNG) để kiểm offline không cần máy.
4. Dựng một app Rust mẫu **trong** `LinuxViolet` (hoặc vendored template +
   `build-rust-app.sh`) build ra `.qeapp` arm64 bằng đường ống trên.
5. Thêm test ghim: build Rust arm64 + `validate_module`, và một test x86_64
   chạy snapshot.
6. Cập nhật `docs/qeaf.md` (§8 bảng công cụ + ghi chú Rust), `docs/README.md`,
   và `docs/BUILD_SYSTEM.md` (yêu cầu `rustc`).

## Ràng buộc cứng

- **ABI v6 prefix đóng băng; ABI hiện hành v9.** Không đổi layout
  `qeaf_app_api_v6`, không đổi header 64 byte `.qen`. Các module mới dùng
  `abi_version: 9` (hoặc v8/v7 nếu chỉ cần dịch vụ tương ứng) và import đúng
  bảng `qeaf_app_api_vN`; xem [qeaf.md](qeaf.md) cho v7/v8/v9 (v9 thêm
  `net.internet`). `qeaf_native_abi.h` là hợp đồng.
- **Không sửa `qen_loader.c`** nếu có thể. Loader chỉ map
  `code|rodata|data|bss`; nếu Rust sinh relocation/GOT mà loader không xử lý
  được, đó là việc của linker (`qenlink.py`) — không nới loader.
- **Không hồi quy đường C.** `make-qen.py`, `test-host.sh`, `qeaf-run`,
  `qeaf-install` phải tiếp tục chạy y như trước cho app C. Đây là điều kiện
  chặn: app C đang chạy thật trên máy.
- **Không kéo libc.** Module freestanding, `no_std`. `rustc` không được thêm
  phụ thuộc ngoài `core`.
- **Không đụng phân vùng `boot`/`recovery`/`userdata`** khi chưa có xác nhận
  rõ ràng của người dùng. Chỉ cài app vào `/opt/apps` qua `qeaf-install`.
- **Không dựa vào Android/APK.** Đây là Linux native thuần.

## Bẫy đã biết (đừng tự phát hiện lại)

- 🔴 **`core::str::from_utf8` link fail** trong module native:
  `undefined symbol: ...3core3str8converts9from_utf8 (no libc)`. Nó kéo theo
  symbol kiểm tra hợp lệ không có libc để resolve. Dùng
  `core::str::from_utf8_unchecked` (hàm thuần, không thêm linkage).
- 🔴 **Rust và C không được trộn.** `qecompile` bác `"Native projects cannot
  mix C and Rust"`. Project Rust **tuyệt đối không** có `src/*.c`; đừng sinh
  `design/ui.json`/`ui_design.c` cho nó.
- 🔴 **`abi_version` trong manifest phải khớp chính xác** `type Api = ApiV6`
  trong `main.rs`. `qeaf_api_supports_v6()` kiểm cả `size` lẫn `abi_version`.
  Lệch → module nạp được nhưng gọi hàm sai.
- 🔴 **Loader từ chối `min_api != abi`** (`qen_loader.c:112`). Đặt
  `min_api` khác `abi_version` là chết ngay, kể cả khi mọi thứ khác đúng.
- 🔴 **Template Rust không được ship `native/<arch>/app.qen`.** Đó là build
  artifact. Nếu nó lọt vào cây mẫu, bản copy `.qen` cũ sẽ che kết quả build
  mới và app ship code cũ dưới manifest mới. (Chính người viết prompt này
  vừa làm dính lỗi đó khi probe — đã dọn, nhưng nó chứng minh cái bẫy là thật.)
- 🔴 **`qeaf-install` yêu cầu `native/arm64/app.qen`** (`qeaf-install:34-36`).
  Nếu manifest khai entry khác và file không tồn tại, nó tự rơi về đường dẫn
  đó rồi báo `"no arm64 module"`. Manifest Rust phải khai đúng đường này.
- ⚠️ **`id` không được chứa `..` hoặc bắt đầu bằng `.`** (`qeaf-install:38-40`).
- ⚠️ **DRM chỉ một master.** Launcher đang giữ màn hình → phải chạy
  `QEAF_HEADLESS=1` khi test qua SSH. Muốn thấy app thật trên màn hình thì
  chạy từ launcher (nó nhường display).
- ⚠️ **Giới hạn gói**: OS (`qeaf-install`, `qen_loader`, `read_file`) **không
  giới hạn kích thước gói hay số entry** (chỉ còn field `uint32` của QEN1 và
  dung lượng `/opt`). SDK mặc định chỉ có trần cứng 4 GiB chống zip-bomb
  (`VQEAF_QEAPP_MAX_BYTES`/`VQEAF_QEAPP_MAX_ENTRIES`, `0` = không trần; xem
  `sdk/compiler/qen.py` vẫn có `MAX_MODULE_SIZE = 8 MiB` cho `.qen`).
  `assets/icon.rgba` đúng 16384 byte (64×64 BGRA); output `print` ≤ 511 byte.
  Đường dẫn `entry` phải nằm trong gói.
- ⚠️ **`-mstrict-align` trên arm64**: loader map theo alignment thường, truy
  cập lệch alignment gây Data Abort DFSC=0x21. `qenrust.py` đã thêm
  `+strict-align`; đừng bỏ.
- ⚠️ Glyph chỉ ASCII: chuỗi tiếng Việt có dấu trong app vẽ thành `?`. Đây là
  hạn chế của `qeaf_host.c`, không phải lỗi cần sửa trong nhiệm vụ này.

## Tiêu chí chấp nhận

Chỉ đánh **VERIFIED** khi có output thật dán vào báo cáo. Không được đánh
VERIFIED vì "biên dịch thành công".

1. **Arm64 module**: lệnh build Rust arm64 chạy không lỗi, sinh `.qen` mà
   `qen.validate_module(..., "arm64")` pass. Dán output thật (kích thước
   code/rodata/data/bss, danh sách exports).
2. **Host x86_64**: `test-host.sh` có nhánh Rust chạy headless,
   `QEAF_SNAPSHOT` sinh PPM → PNG, không lỗi. Dán output + cho biết PNG có
   nội dung (không phải khung trắng/rỗng).
3. **Trên máy thật**:
   - `qeaf-install /tmp/<gói>.qeapp` → in `INSTALL-OK <id>`
   - `QEAF_HEADLESS=1 /usr/bin/qeaf-run /opt/apps/<id>` nạp module, in
     `abi=6`, `create()` trả handle khác NULL, `start() = 0`, có `stop`,
     `destroy`, không có `load failed`.
   - Dán nguyên văn output. Đây là bằng chứng duy nhất được chấp nhận cho
     "chạy được trên máy".
4. **Không hồi quy C**: `bash tools/qeaf/test-host.sh` vẫn xanh; app C cũ
   vẫn cài và chạy (`org.vqeaf.productlist` nếu còn trên máy).
5. **Test ghim**: có test build Rust arm64 + validate, và một test x86_64
   snapshot. Test phải fail được khi đường Rust hỏng (nêu rõ nó bắt gì).
6. **Tài liệu**: `docs/qeaf.md`, `docs/README.md`, `docs/BUILD_SYSTEM.md`
   cập nhật; nêu rõ `rustc` là yêu cầu build và target nào cần cài.

## Định dạng báo cáo

Ngắn, có bằng chứng, không tô hồng:

```
## Đã làm
- <file:dòng> — thay đổi gì, vì sao

## Bằng chứng
- arm64: <output, kèm kích thước module>
- host x86_64: <output, đường dẫn PNG>
- máy thật: <output nguyên văn của qeaf-install + qeaf-run>

## Chưa làm / còn chặn
- <mục> — lý do, bằng chứng

## Rủi ro hồi quy
- <đường C đã kiểm thế nào>
```

## Ghi chú cuối

Trước khi viết code, **đọc** `tools/qeaf/src/qen_loader.c` và
`sdk/compiler/qenrust.py` — chúng ngắn và là hợp đồng thật. Prompt này mô tả
khoảng trống đo được, nhưng nếu mã nói khác, **mã đúng**: dừng lại, sửa hiểu
biết của mình, rồi báo lại chỗ prompt này sai.
