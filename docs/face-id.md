# Face ID & Mật mã (Cài đặt)

Cài đặt hệ thống có mục **Cài đặt → Bảo mật → Face ID & Mật mã** (icon mặt
Material `face`), quản lý Face ID, mật mã mở khóa và các ứng dụng được bảo vệ.
Nguồn UI/state nằm ở `tools/shell-vq/screens_faceid.c`, dùng chung keypad PIN
với OOBE và màn hình khóa (`screens_oobe.c`). Pipeline ảnh/template thật nằm ở
`tools/faceid/` (`faceid.c`, `faceid_cli.c`) và được gọi qua
`/usr/bin/nova-faceid` (wrapper của `/usr/bin/nova-camera --faceid`).

## 0. Provider thật (camera) và provider mô phỏng

- **Provider thật (`nova-faceid`)** được dùng tự động khi `nova-faceid status`
  trả `READY`:
  - **UVC**: có `/dev/video*` driver `uvcvideo` hỗ trợ MJPEG/YUYV (webcam USB
    qua OTG) — hoạt động ngay trên kernel hiện tại.
  - **Camera trước nội bộ**: khi driver capture camera trước đã đủ, cấu hình
    `/opt/state/faceid_capture_cmd` (hoặc env `NOVA_FACEID_CAPTURE_CMD`) là một
    lệnh shell dùng biến `NOVA_FACEID_FRAME`, ghi một ảnh RGB/JPEG/PNG/PPM vào
    đường dẫn đó. `status` báo `READY backend=internal`. Hiện tại pipeline
    Spectra/camctl của violet chưa capture được camera trước nên backend này
    chưa được bật trên máy.
- **Provider mô phỏng** chỉ được dùng khi **không có backend camera nào READY**
  và chưa có template thật; UI ghi rõ `Nhà cung cấp: Mô phỏng (chưa có driver
  camera)` so với `Camera thật (...)`.
- Khi template thật (`magic NOVAFACE`) đã đăng ký, shell **không bao giờ** tự
  động mô phỏng thành công thay thế: nếu provider không sẵn sàng, màn hình khóa
  và app-gate yêu cầu mật mã dự phòng. Template mô phỏng cũ (token 64 hex) vẫn
  giữ luồng quét mô phỏng để tương thích ngược.

## 1. Màn hình chính `Face ID & Mật mã`

- **Thẻ trạng thái:** badge icon `face`, trạng thái `Đã thiết lập` /
  `Chưa thiết lập`, `Diện mạo thay thế: Đã thiết lập / Chưa thiết lập`, dòng
  nhà cung cấp (`Camera thật (nhận diện khuôn mặt)` / `Mô phỏng (chưa có
  driver camera)` / `Face ID thật - driver camera chưa sẵn sàng`); nhắc đặt
  mật mã trước nếu chưa có PIN.
- **Tạo Face ID / Đặt lại Face ID:** khi chưa đăng ký hiện *Tạo Face ID*; khi
  đã đăng ký hiện *Đặt lại Face ID*. Chưa có PIN thì mở luồng tạo PIN trước
  rồi tự động vào quét; đặt lại Face ID yêu cầu nhập PIN hiện tại.
- **Sử dụng Face ID cho:**
  - `Mở khóa điện thoại` — công tắc bật/tắt (`/opt/state/faceid_unlock`).
  - `Tự động điền mật khẩu` — công tắc bật/tắt
    (`/opt/state/faceid_autofill`).
  - `Thiết lập diện mạo thay thế` — yêu cầu PIN, quét 2 vòng, lưu
    `/opt/state/faceid_alt_template`; hiển thị `Đã thiết lập` sau khi xong.
  - `Đổi mật mã` (hoặc `Đặt mật mã` nếu chưa có) — xác minh PIN cũ → nhập PIN
    mới → xác nhận; lưu SHA-256 vào `/opt/state/pin_sha256` (cùng định dạng
    OOBE/màn hình khóa).
- **Gỡ Face ID / Gỡ mật mã:**
  - `Gỡ Face ID` (khi đã đăng ký) — yêu cầu nhập PIN hiện tại, sau đó xoá
    `faceid_template`, `faceid_alt_template`, `faceid_apps` và session xác thực;
    khoá màn hình/app-gate dùng Face ID tắt ngay, PIN vẫn giữ nguyên.
  - `Gỡ mật mã` (khi đã đặt PIN) — yêu cầu nhập PIN hiện tại rồi xoá
    `/opt/state/pin_sha256`; nếu còn Face ID thì chặn với thông báo “Hãy gỡ
    Face ID trước khi gỡ mật mã”. Sau khi gỡ, màn hình khóa/OOBE không còn mã
    4 số và chức năng Face ID cần đặt lại mật mã trước khi tạo lại.
- **Ứng dụng & truy cập:**
  - `Ứng dụng đang dùng Face ID` → màn hình danh sách ứng dụng có công tắc
    bật/tắt yêu cầu Face ID (lưu `/opt/state/faceid_apps`).
  - `Cài đặt truy cập` → công tắc `Mở khóa điện thoại`,
    `Tự động điền mật khẩu`, `Yêu cầu Face ID khi mở ứng dụng`
    (`/opt/state/faceid_app_gate`), `Tự động khóa lại khi rời ứng dụng`
    (`/opt/state/faceid_relock`), `Lá chắn bảo mật`
    (`/opt/state/faceid_shield`), `Tự che sau` (`/opt/state/shield_timeout`,
    30 giây / 1 phút / 5 phút) và lối vào danh sách ứng dụng.

## 1.1 Lá chắn bảo mật (lớp phủ che nội dung)

- Khi bật và đã có Face ID + mật mã, sau khoảng `Tự che sau` không có thao
  tác (và màn hình đang bật, không ở màn hình khoá/OOBE) shell dựng **lớp phủ
  toàn màn hình**: nền đục hoàn toàn, thẻ “Nội dung được bảo vệ”, thanh tiến
  trình quét và hai nút `Khoá máy` / `Dùng mật mã`.
- Màn hình phía dưới **không được vẽ** khi lá chắn bật (`shell_rebuild()`
  chọn `vq_build_shield()` trước mọi màn khác), nên không ai đọc được nội
  dung; trạng thái màn hình cũ giữ nguyên và hiện lại y nguyên sau khi xác
  thực thành công.
- Camera tự quét lại template đã đăng ký (`FJ_SHIELD`); khớp thì hạ lá
  chắn, không khớp thì giữ nguyên kèm nút thử lại. `Dùng mật mã` mở keypad
  4 số dùng chung; đúng mã cũng hạ lá chắn. `Khoá máy` chuyển sang màn hình
  khoá. Mọi tap/gesture bị chặn khi lá chắn đang bật.
- Sau khi hạ, có khoảng giữ bằng đúng `Tự che sau` để lá chắn không bật lại
  ngay trong lúc người dùng chưa chạm gì.
- Phím nguồn vẫn tắt/mở màn hình bình thường; nếu về màn hình khoá thì lá
  chắn tự hạ vì màn khoá đã che nội dung.

## 2. Luồng Face ID

- **Đăng ký / đặt lại / diện mạo thay thế:** màn hình quét 2 vòng (`Vòng 1/2 ·
  Nhìn thẳng`, `Vòng 2/2 · Nghiêng đầu nhẹ`) có thanh tiến trình, hai chấm
  bước.
  - **Provider thật:** shell chạy nền `nova-faceid enroll --out <tệp tạm>`;
    provider chụp 3 khung hình (camera/UVC hoặc capture command), phát hiện
    khuôn mặt (vùng da lớn nhất), kiểm tra chuyển động giữa các khung (liveness
    cơ bản), tạo template 20×20 grayscale đã histogram-equalize + chuẩn hoá
    vector, trung bình nhiều khung và ghi tệp `NOVAFACE` 416 byte (atomic
    rename, mode 0600). Shell chỉ chuyển tệp tạm vào `faceid_template` /
    `faceid_alt_template` khi tiến trình con thoát 0 và tệp hợp lệ; lỗi/timeout
    10 s báo `Không nhận diện được khuôn mặt - thử lại`.
  - **Provider mô phỏng (legacy):** tự hoàn tất sau 2×1,4 s và sinh token 64
    hex như trước. Đặt lại Face ID xoá diện mạo thay thế cũ. Rời màn hình giữa
    chừng huỷ job và thay đổi.
- **Xác thực thật:** `nova-faceid verify --template <primary> [--alt <alt>]`
  chụp 3 khung, kiểm tra liveness, so khớp cosine similarity với template
  (ngưỡng lưu trong template, mặc định `760/1000`); provider thoát 0 = match,
  1 = không khớp/liveness/no-face, 2 = thiếu template/lỗi/không có camera.
- **Mở khóa màn hình khóa:** khi đã đăng ký, công tắc `Mở khóa điện thoại`
  bật và có PIN, màn hình khóa hiện thẻ kính tối `Face ID`, icon `face`, thanh
  tiến trình quét phía trên keypad mật mã dự phòng. Provider thật chạy job
  verify nền (~1,6 s thanh tiến trình tối đa 92% tới khi con thoát); thành công
  tự về Home; thất bại hiện `Không nhận diện được - chạm để thử lại`; thiếu
  driver hiện `Face ID không sẵn sàng - nhập mật mã`. Chạm vùng Face ID để quét
  lại; nhập mật mã vẫn dùng được bất cứ lúc nào. Tắt công tắc hoặc chưa đăng
  ký thì màn hình khóa dùng keypad PIN như cũ. Template mô phỏng cũ giữ timer
  ~0,95 s như trước.
- **Khóa ứng dụng:** khi mở ứng dụng có trong danh sách và bật
  `Yêu cầu Face ID khi mở ứng dụng`, shell hiện màn hình `Face ID` với tên
  ứng dụng, chạy job verify thật (hoặc timer mô phỏng với template cũ); thành
  công mới tiếp tục `shell_launch`. Thất bại giữ màn hình gate và chạm vùng
  quét để thử lại; thiếu provider hiện thông báo dùng mật mã. Có nút
  `Dùng mật mã` chuyển sang keypad PIN dự phòng và `Huỷ` quay lại. Công tắc
  `Tự động khóa lại khi rời ứng dụng` bật: mỗi lần mở đều xác thực; tắt: xác
  thực một lần cho tới khi màn hình khóa.
- **Đổi mật mã:** xác minh PIN hiện tại (nếu có), nhập mã mới 4 chữ số, nhập
  lại xác nhận; sai mã hiện thông báo đỏ và cho nhập lại. Mật mã mới có hiệu
  lực ngay ở màn hình khóa, OOBE và Face ID.

## 3. Lưu trữ (`/opt/state`, override `NOVA_FACEID_DIR` cho test)

| Tệp | Ý nghĩa |
|---|---|
| `faceid_template` | template diện mạo chính: nhị phân `NOVAFACE` 416 B (thật) hoặc token 64 hex (mô phỏng cũ); presence = đã đăng ký Face ID |
| `faceid_alt_template` | template diện mạo thay thế (cùng định dạng) |
| `faceid_unlock` | bật/tắt mở khóa điện thoại bằng Face ID (mặc định 1) |
| `faceid_autofill` | bật/tắt xác thực Face ID cho tự động điền mật khẩu (mặc định 1) |
| `faceid_app_gate` | bật/tắt yêu cầu Face ID khi mở ứng dụng (mặc định 1) |
| `faceid_relock` | bật/tắt tự động khóa lại mỗi lần mở (mặc định 1) |
| `faceid_shield` | bật/tắt lá chắn bảo mật (mặc định 0) |
| `shield_timeout` | số giây không chạm trước khi che (15..600, mặc định 30) |
| `faceid_apps` | mỗi dòng một app id được yêu cầu Face ID |
| `pin_sha256` | băm SHA-256 của PIN 4 chữ số (dùng chung OOBE/lock) |

## 4. Giới hạn hiện tại & hướng hoàn thiện

- **Provider thật hiện có:** UVC camera qua V4L2 (webcam USB OTG) hoạt động
  ngay; backend camera trước nội bộ chờ driver capture hoàn chỉnh (khi có đủ
  driver, đặt `/opt/state/faceid_capture_cmd` là lệnh ghi ảnh vào
  `$NOVA_FACEID_FRAME`; `nova-faceid status` tự chuyển sang
  `READY backend=internal` và UI dùng provider thật không cần sửa shell).
- **Đây là face unlock 2D bằng camera**, không phải Face ID 3D/IR bảo mật:
  phát hiện mặt bằng ngưỡng màu da (YCbCr) + thành phần liên thông lớn nhất,
  template 20×20 grayscale normalized cosine; liveness chỉ kiểm tra khác biệt
  khung hình cơ bản; không chống spoof nâng cao, không so khớp trong TEE/secure
  world. Template là descriptor (không phải ảnh gốc) lưu `/opt/state` mode
  0600 nhưng chưa mã hoá; cần bảo vệ khi làm bảo mật thật.
- Khi chưa có camera backend hoặc chưa đăng ký thật, UI dùng provider mô phỏng
  và ghi rõ trên thẻ trạng thái; mật mã 4 số vẫn là fallback bắt buộc.
- `Tự động điền mật khẩu` hiện lưu công tắc trạng thái (`faceid_autofill`)
  để các thành phần UI/password field đọc; chưa có kho mật khẩu đã lưu hệ
  thống để điền tự động.
- PIN hiện là 4 chữ số băm SHA-256 không muối (cùng chuẩn OOBE cũ); nên nâng
  cấp sang PBKDF2/salt + giới hạn thử khi làm bảo mật thực tế.

## 5. Kiểm thử

- `bash tools/faceid/test-host.sh` → `FACEID_SELFTEST_PASS same=979
  diff=377 motion=305 threshold=760`, `FACEID_PROVIDER_HOST_OK` (enroll/verify
  ảnh tổng hợp, alternate template, liveness chặn ảnh tĩnh, template lỗi,
  capture command nội bộ).
- `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` →
  **`FACEID_HOST_TEST_PASS fails=0`** (luồng mô phỏng cũ + provider thật mock:
  enroll/verify, alternate, gate fail→retry, lock unlock, provider mất thì
  không mở khóa; đăng ký/đặt lại, công tắc, danh sách ứng dụng, gate bypass
  một lần, đổi PIN, parent sub-screens; lá chắn bảo mật: bật/tắt, chu kỳ
  30/60/300 giây, quét thật hạ lá chắn, nhập PIN dự phòng hạ lá chắn, khoảng
  giữ sau khi hạ).
- Build/rootfs: `build/make_rootfs.sh` rc=0; `nova-camera` (kèm `--faceid` +
  `tools/faceid`) 925.880 B static aarch64; wrapper `/usr/bin/nova-faceid`
  279 B; `/root/build/initramfs.cpio.lzma` **29.512.592 B**; chưa build
  boot/recovery, chưa flash.
- Preview host: `out/vqg-demo/shell-settings.png`,
  `shell-faceid.png`, `shell-faceid-apps.png`, `shell-faceid-access.png`,
  `shell-faceid-enroll.png`, `shell-faceid-alt.png`, `shell-faceid-pin.png`,
  `shell-faceid-gate.png`, `shell-faceid-gate-pin.png`, `shell-lock.png`
  (có Face ID), `shell-faceid-land.png`, `shell-lock-land.png`,
  `shell-shield.png`, `shell-shield-pin.png`.
- `bash tools/shell/preview.sh` rc=0.
- Build `make_rootfs.sh`, `build_boot.sh`, `make_recovery.sh` rc=0; shell mới
  hot-swap lên máy thật (`nova-shell 55742beb…`); shell đang chạy pid 699 giữ
  inode cũ nên cần restart/reboot/flash để dùng UI mới.

- Gỡ Face ID / Gỡ mật mã: `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` →
  **`FACEID_HOST_TEST_PASS fails=0`** (chặn gỡ mật mã khi còn Face ID, gỡ Face
  ID sau khi xác minh PIN → xoá template/alt/apps, gỡ mật mã sau khi xác minh
  PIN); preview `out/vqg-demo/shell-faceid-remove.png`; `build/make_rootfs.sh`
  rc=0 (`nova-shell` 2.119.320 B, initramfs LZMA 29.512.216 B; chưa flash).
