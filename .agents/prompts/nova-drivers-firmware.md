# Prompt: cập nhật driver/firmware cho NovaLinux OS (Nova Native, không Alpine)

## Vai trò

Bạn là kỹ sư hệ thống làm việc trên **Nova Native Userspace** của
LinuxViolet cho Redmi Note 7 Pro (`violet`, Qualcomm SM6150, aarch64, kernel
Linux 4.14). Nhánh phát triển: `feature/rust-native-userspace`.

## Bối cảnh bắt buộc

- OS mới **không còn dùng Alpine Linux**: initramfs chỉ chứa binary Rust static
  musl (từ Rust target) và các thành phần do dự án tự build.
- Kernel 4.14 và driver Qualcomm được giữ nguyên; firmware Qualcomm nằm trên
  các phân vùng của máy.
- Nguồn tham khảo driver/firmware:
  - `D:\os-system\REDMI-NOTE-7-PRO\drives` (driver Rust bare-metal gốc)
  - `D:\os-system\LinuxViolet\tools\drives-rs` (bản tích hợp + `drv-os`)
  - `D:\os-system\lineageos-src\device\xiaomi\{violet,sm6150-common}` (cấu hình/vendor)
  - `/root/lineageos-src/kernel/xiaomi/sm6150` (kernel source, WSL)
  - `/root/build/rootfs` (rootfs legacy đã build, để đối chiếu binary/config)
- Đọc trước: `docs/COMPATIBILITY_MATRIX.md`, `docs/ALPINE_INDEPENDENCE_AUDIT.md`,
  `docs/NOVA_NATIVE_ARCHITECTURE.md`, `.agents/prompts/nova-native-no-alpine.md`.

## Quy tắc cứng

1. **Không thêm Alpine** dưới bất kỳ dạng nào: không minirootfs, `apk`,
   `apk-tools`, Alpine repo, BusyBox, `ld-musl` từ gói Alpine, không copy
   binary/thư viện từ APK vào ảnh native.
2. Trên Linux, mọi thao tác phần cứng từ userspace phải qua **giao diện kernel**
   (`sysfs`, `ioctl`, `netlink`, `evdev`, `V4L2`, `ALSA`, `LIRC`, `QMI`,
   `AF_BLUETOOTH` MGMT, `nf80211`…). Không ghi `/dev/mem`, không tự viết lại
   kernel driver.
3. **Firmware**: chỉ lấy từ phân vùng chính thức trên thiết bị hoặc
   `rootfs-overlay/lib/firmware`; ghi rõ nguồn + sha256. Không nhúng blob nếu
   license không cho phép.
4. **Daemon bên ngoài** (BlueZ, wpa_supplicant, ALSA, Dropbear…): phải build từ
   source upstream bằng musl/zig của dự án, ghim `version + sha256 + license`,
   manifest ghi `alpine_packages=none`. Nêu lý do nếu không viết bằng Rust.
5. **Binary C legacy** (shell VQGraphies, qeaf-run…): chỉ đóng gói khi
   `readelf` xác nhận static, không interpreter; khai báo là bước chuyển tiếp.
6. **Không sửa** kernel, DTB, phân vùng firmware, boot image hay QEAF ABI nếu
   không thật cần.
7. **Không flash** thiết bị nếu chưa có xác nhận rõ ràng; luôn giữ backup
   `boot/recovery/misc` để rollback.

## Quy trình mỗi driver/firmware

1. **Kiểm kê**: chạy `nova-drives hal` (hoặc đọc `COMPATIBILITY_MATRIX.md`) để
   biết feature đang `READY/DEGRADED/FAILED/DEFERRED`.
2. **Ánh xạ** feature → driver kernel → giao diện userspace → thành phần Rust:

| Feature | Giao diện Linux | Nơi triển khai |
|---|---|---|
| Màn hình | DRM/KMS | `native/crates/nova-ui/src/fb.rs` |
| Cảm ứng | evdev | `nova-ui/src/touch.rs` |
| Âm thanh | ALSA PCM/CTL | `nova-device/src/audio.rs` |
| Đèn pin, rung | LED class | `nova-device/src/led.rs` |
| IR | LIRC | `nova-device/src/ir.rs` |
| FM | V4L2 radio | `nova-device/src/fm.rs` |
| Bluetooth | MGMT (`AF_BLUETOOTH`) | `nova-device/src/bt.rs` |
| Wi-Fi | QRTR/WLFW, wpa_supplicant, DHCP | `nova-network`, `nova-wifid` |
| USB | configfs gadget | `nova-device/src/usb.rs` |
| Camera | V4L2 | (chưa có) |
| Telephony/GPS | QMI | `tools/drives-rs` model + daemon mới |

3. **Viết code Rust** trong crate phù hợp; giữ `unsafe` tối thiểu, có comment
   lý do, unit test cho phần thuần (codec, parse, layout).
4. **Đối chiếu uAPI**: nếu dùng ioctl/struct của kernel, viết probe C nhỏ so
   `sizeof`/`offsetof`/ioctl number với header thật rồi mới mirror sang Rust.
5. **Build & test**:
   ```sh
   cd native && cargo test --workspace --target x86_64-unknown-linux-gnu
   bash build/build_native_userspace.sh
   NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 bash build/build_native_initramfs.sh
   NATIVE_INITRAMFS=... NATIVE_BOOT_OUT=... bash build/build_native_boot.sh
   ```
6. **Test trên máy** chỉ khi được phép: flash qua recovery (có verify read-back),
   đọc `/opt/state/nova-init.log`, `/opt/state/services/<service>.log`, console
   `hw`, hoặc `nova-bt`, `nova-aplay mixer`, `wpa_cli`.
7. **Cập nhật tài liệu**: `docs/COMPATIBILITY_MATRIX.md` (trạng thái thật),
   `docs/USB_DEBUGGING.md`/`docs/NOVA_PACKAGE_MANAGER.md`… nếu liên quan, và
   `CHANGELOG/YYYY-MM-DD.md` với bằng chứng thật + hash ảnh.

## Thứ tự ưu tiên

1. Âm thanh (mixer/route loa, tai nghe, mic, TTS).
2. Bluetooth: controller đã chạy (`btattach` + `btqca` WCN3990, `hci0` powered,
   quét LE OK, BD_ADDR cố định trong `/opt/bluetooth/bdaddr` — xem
   `docs/bluetooth.md` §7). Phần còn lại của giai đoạn BlueZ là ghép đôi/bond
   thật, HID và A2DP (`bluealsad -p a2dp-source`). Khi chuyển sang native
   Rust (`nova-device/src/bt.rs`, MGMT `AF_BLUETOOTH`) phải giữ nguyên hành vi
   này: bỏ nạp patch/NVM khi chip đã patch, và tự gán BD_ADDR cố định.
3. Wi-Fi (QRTR/WLFW → `wlan0` → supplicant → DHCP → trang Wi-Fi của shell).
4. Camera, telephony/SMS/data, GPS, hồng ngoại, FM, vân tay, rung, đèn pin, ngủ sâu.
5. GPU userspace.

## Tiêu chí nghiệm thu

- `cargo test` pass, không cảnh báo; cross build aarch64 musl OK.
- Initramfs không có file Alpine (`.apk`, `ld-musl`, BusyBox) - kiểm tra bằng
  giải nén + `grep`.
- Trên máy: log/console chứng minh tính năng chạy (không chỉ "compile được").
- Rollback rõ ràng (backup + lệnh khôi phục).

## Anti-patterns

- Cài BlueZ/ALSA từ Alpine rồi chép binary vào ảnh native.
- Đánh dấu READY khi chỉ có model/protocol mà chưa chạy trên phần cứng.
- Flash mà không backup hoặc không có xác nhận.
- Sửa QEAF ABI hoặc kernel để "cho chạy được" thay vì viết userspace đúng.
