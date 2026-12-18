# Face ID & Mật mã (Cài đặt)

Cài đặt hệ thống có mục **Cài đặt → Bảo mật → Face ID & Mật mã** (icon mặt
Material `face`), quản lý Face ID, mật mã mở khóa và các ứng dụng được bảo vệ.
Nguồn UI/state nằm ở `tools/shell-vq/screens_faceid.c`, dùng chung keypad PIN
với OOBE và màn hình khóa (`screens_oobe.c`).

## 1. Màn hình chính `Face ID & Mật mã`

- **Thẻ trạng thái:** badge icon `face`, trạng thái `Đã thiết lập` /
  `Chưa thiết lập`, `Diện mạo thay thế: Đã thiết lập / Chưa thiết lập`; nhắc
  đặt mật mã trước nếu chưa có PIN.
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
- **Ứng dụng & truy cập:**
  - `Ứng dụng đang dùng Face ID` → màn hình danh sách ứng dụng có công tắc
    bật/tắt yêu cầu Face ID (lưu `/opt/state/faceid_apps`).
  - `Cài đặt truy cập` → công tắc `Mở khóa điện thoại`,
    `Tự động điền mật khẩu`, `Yêu cầu Face ID khi mở ứng dụng`
    (`/opt/state/faceid_app_gate`), `Tự động khóa lại khi rời ứng dụng`
    (`/opt/state/faceid_relock`) và lối vào danh sách ứng dụng.

## 2. Luồng Face ID

- **Đăng ký / đặt lại / diện mạo thay thế:** màn hình quét 2 vòng (`Vòng 1/2 ·
  Nhìn thẳng`, `Vòng 2/2 · Nghiêng đầu nhẹ`) có thanh tiến trình, hai chấm
  bước và tự hoàn tất sau 2×1,4 s. Khi xong sinh token 64 hex, lưu
  `faceid_template` (hoặc `faceid_alt_template`); đặt lại Face ID xoá diện mạo
  thay thế cũ. Rời màn hình giữa chừng huỷ thay đổi.
- **Mở khóa màn hình khóa:** khi đã đăng ký, công tắc `Mở khóa điện thoại`
  bật và có PIN, màn hình khóa hiện thẻ kính tối `Face ID`, icon `face`, thanh
  tiến trình quét tự động (~0,95 s) phía trên keypad mật mã dự phòng. Quét
  xong tự về Home; nhập mật mã vẫn dùng được bất cứ lúc nào. Tắt công tắc
  hoặc chưa đăng ký thì màn hình khóa dùng keypad PIN như cũ.
- **Khóa ứng dụng:** khi mở ứng dụng có trong danh sách và bật
  `Yêu cầu Face ID khi mở ứng dụng`, shell hiện màn hình `Face ID` với tên
  ứng dụng, quét tự động; thành công mới tiếp tục `shell_launch`. Có nút
  `Dùng mật mã` chuyển sang keypad PIN dự phòng và `Huỷ` quay lại. Chạm vùng
  quét để quét lại. Công tắc `Tự động khóa lại khi rời ứng dụng` bật: mỗi lần
  mở đều xác thực; tắt: xác thực một lần cho tới khi màn hình khóa.
- **Đổi mật mã:** xác minh PIN hiện tại (nếu có), nhập mã mới 4 chữ số, nhập
  lại xác nhận; sai mã hiện thông báo đỏ và cho nhập lại. Mật mã mới có hiệu
  lực ngay ở màn hình khóa, OOBE và Face ID.

## 3. Lưu trữ (`/opt/state`, override `NOVA_FACEID_DIR` cho test)

| Tệp | Ý nghĩa |
|---|---|
| `faceid_template` | token diện mạo chính (presence = đã đăng ký Face ID) |
| `faceid_alt_template` | token diện mạo thay thế |
| `faceid_unlock` | bật/tắt mở khóa điện thoại bằng Face ID (mặc định 1) |
| `faceid_autofill` | bật/tắt xác thực Face ID cho tự động điền mật khẩu (mặc định 1) |
| `faceid_app_gate` | bật/tắt yêu cầu Face ID khi mở ứng dụng (mặc định 1) |
| `faceid_relock` | bật/tắt tự động khóa lại mỗi lần mở (mặc định 1) |
| `faceid_apps` | mỗi dòng một app id được yêu cầu Face ID |
| `pin_sha256` | băm SHA-256 của PIN 4 chữ số (dùng chung OOBE/lock) |

## 4. Giới hạn hiện tại & hướng hoàn thiện

- Thiết bị chưa có driver/pipeline nhận diện khuôn mặt khả dụng (camera
  trong Qualcomm Spectra mới ở mức thử nghiệm, `nova-camera` chỉ UVC; không
  có biometric HAL). Vì vậy **provider Face ID hiện tại là provider cục bộ
  mô phỏng**: đăng ký lưu token cục bộ, quét tự động xác thực và **luôn có
  mật mã dự phòng**; đây chưa phải nhận diện khuôn mặt sinh trắc học thật.
  Khi có pipeline camera/nhận diện, chỉ cần thay lớp provider trong
  `screens_faceid.c`, giữ nguyên state/UI/lock/app-gate.
- `Tự động điền mật khẩu` hiện lưu công tắc trạng thái (`faceid_autofill`)
  để các thành phần UI/password field đọc; chưa có kho mật khẩu đã lưu hệ
  thống để điền tự động.
- PIN hiện là 4 chữ số băm SHA-256 không muối (cùng chuẩn OOBE cũ); nên nâng
  cấp sang PBKDF2/salt + giới hạn thử khi làm bảo mật thực tế.

## 5. Kiểm thử

- `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` →
  **`FACEID_HOST_TEST_PASS fails=0`** (đăng ký/đặt lại/diện mạo thay thế,
  công tắc, danh sách ứng dụng, gate bypass một lần, đổi PIN, quét mở khóa
  màn hình khóa, parent sub-screens).
- Preview host: `out/vqg-demo/shell-settings.png`,
  `shell-faceid.png`, `shell-faceid-apps.png`, `shell-faceid-access.png`,
  `shell-faceid-enroll.png`, `shell-faceid-alt.png`, `shell-faceid-pin.png`,
  `shell-faceid-gate.png`, `shell-faceid-gate-pin.png`, `shell-lock.png`
  (có Face ID), `shell-faceid-land.png`, `shell-lock-land.png`.
- `bash tools/shell/preview.sh` rc=0.
- Build `make_rootfs.sh`, `build_boot.sh`, `make_recovery.sh` rc=0; shell mới
  hot-swap lên máy thật (`nova-shell 55742beb…`); shell đang chạy pid 699 giữ
  inode cũ nên cần restart/reboot/flash để dùng UI mới.
