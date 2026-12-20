---
name: Nova Native Drivers
description: Update or bring up hardware drivers/firmware on the Alpine-free Nova Native userspace (Rust) for the Redmi Note 7 Pro (violet, SM6150, kernel 4.14): map a hardware feature to its Linux kernel interface, build self-managed daemons, test on host and device, and record the real state.
---

# Nova Native Drivers skill

Dùng khi cần làm cho một tính năng phần cứng hoạt động trên **Nova Native
Userspace** (nhánh `feature/rust-native-userspace`) mà **không dùng Alpine
Linux**. Đây là workflow của repo LinuxViolet; đọc kèm
`.agents/prompts/nova-native-no-alpine.md` và
`.agents/prompts/nova-drivers-firmware.md`.

## 1. Bối cảnh

- Thiết bị: Redmi Note 7 Pro (`violet`), Qualcomm SM6150, aarch64, kernel
  Linux 4.14 (giữ nguyên, driver Qualcomm nằm trong kernel).
- OS: initramfs Rust static musl (`native/`), `nova-init` là PID 1,
  `nova-serviced` quản lý service.
- **Không Alpine:** không minirootfs, `apk`, BusyBox hay musl lấy từ APK.
- Thư mục driver tham khảo:
  - `D:\os-system\REDMI-NOTE-7-PRO\drives` - driver Rust bare-metal gốc.
  - `D:\os-system\LinuxViolet\tools\drives-rs` - bản tích hợp + `drv-os`.
  - `D:\os-system\lineageos-src\device\xiaomi\{violet,sm6150-common}` - config/vendor.
  - `/root/lineageos-src/kernel/xiaomi/sm6150` (WSL) - kernel source.
  - `/root/build/rootfs` (WSL) - rootfs legacy để đối chiếu.

## 2. Nguyên tắc

1. Trên Linux, userspace chỉ chạm phần cứng qua **giao diện kernel**. Không
   `/dev/mem`, không tự viết kernel driver.
2. Firmware: từ phân vùng chính thức trên máy hoặc `rootfs-overlay/lib/firmware`;
   ghi nguồn + sha256; không nhúng blob không rõ license.
3. Daemon ngoài (BlueZ, wpa_supplicant, ALSA…): build từ upstream với musl/zig
   của dự án, ghim version + sha256 + license, manifest `alpine_packages=none`.
4. Binary C legacy chỉ được đóng gói khi static (`readelf` không interpreter).
5. Không sửa kernel/DTB/phân vùng/ABI trừ khi thật cần; không flash khi chưa
   có xác nhận, luôn có backup rollback.

## 3. Ánh xạ feature → giao diện → nơi code

| Feature | Giao diện Linux | Vị trí |
|---|---|---|
| Màn hình | DRM/KMS | `native/crates/nova-ui/src/fb.rs` |
| Cảm ứng | evdev | `native/crates/nova-ui/src/touch.rs` |
| Âm thanh | ALSA PCM/CTL | `native/crates/nova-device/src/audio.rs` |
| Đèn pin, rung | LED class | `native/crates/nova-device/src/led.rs` |
| IR | LIRC | `native/crates/nova-device/src/ir.rs` |
| FM | V4L2 radio | `native/crates/nova-device/src/fm.rs` |
| Bluetooth | MGMT (`AF_BLUETOOTH`) | `native/crates/nova-device/src/bt.rs` |
| Wi-Fi | QRTR/WLFW, wpa_supplicant, DHCP | `native/crates/nova-network/`, `nova-wifid` |
| USB | configfs gadget | `native/crates/nova-device/src/usb.rs` |
| Storage/GPT | block/sysfs | `native/crates/nova-storage/`, `nova-device` |
| Camera | V4L2 | chưa có |
| Telephony/GPS | QMI | model ở `tools/drives-rs` + daemon mới |

## 4. Quy trình

1. **Kiểm kê hiện trạng** (trên máy hoặc từ tài liệu):
   `docs/COMPATIBILITY_MATRIX.md`, `nova-drives hal`,
   `/sys/class`, `/proc`, log `/opt/state/nova-init.log`.
2. **Xác định** driver kernel nào đang bind, node `/dev` nào xuất hiện, thiếu
   firmware hay thiếu daemon.
3. **Viết Rust** trong crate phù hợp:
   - Tối thiểu `unsafe`, mỗi block có comment lý do.
   - Tách phần thuần (codec, parse, layout, policy) để unit test.
   - Nếu dùng uAPI, viết probe C nhỏ in `sizeof`/`offsetof`/ioctl number từ
     header thật của máy, rồi mới mirror sang Rust.
   - Thiếu nguồn daemon: dựng từ upstream bằng `zig cc -target aarch64-linux-musl`
     và ghi manifest như `build/build_dropbear.sh`, `build/build_wpa.sh`.
4. **Build/test**:
   ```sh
   cd native && cargo test --workspace --target x86_64-unknown-linux-gnu
   bash build/build_native_userspace.sh
   NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 bash build/build_native_initramfs.sh
   NATIVE_INITRAMFS=... NATIVE_BOOT_OUT=... bash build/build_native_boot.sh
   bash native/tests/boot_rehearsal.sh
   ```
5. **Test trên máy** (chỉ khi được xác nhận): flash qua recovery, đọc
   `/opt/state/nova-init.log`, `/opt/state/services/<svc>.log`, console
   `hw`/`ps`/`log`, hoặc `nova-bt`, `nova-aplay mixer`, `wpa_cli`.
6. **Ghi tài liệu**: `docs/COMPATIBILITY_MATRIX.md` (trạng thái thật),
   `CHANGELOG/YYYY-MM-DD.md` (lệnh, log, hash ảnh, phần chưa test).

## 5. Kiểm thử và nghiệm thu

| Mức | Cách | Bắt buộc |
|---|---|---|
| Unit | `cargo test` trên host, test codec/parse/layout/sysfs giả | có |
| Cross | `build_native_userspace.sh` ra aarch64 musl static | có |
| Rehearsal | `native/tests/boot_rehearsal.sh` (PID 1 namespace, không reboot) | khi đổi init |
| Thật | Flash có verify read-back, rồi log/console trên máy | khi có xác nhận |

Không đánh dấu xong nếu chỉ compile. Ảnh phải không có `.apk`, `ld-musl`
Alpine hay BusyBox; mọi ELF phải static hoặc được khai báo legacy.

## 6. Rollback

- Backup phân vùng: `D:\backups\violet-pre-nova-native-20261219-141354`
  (`boot/recovery/misc` + `SHA256SUMS.txt`).
- Khôi phục từ recovery: `dd` ảnh backup vào phân vùng, đọc lại xác minh.
- Hoặc `fastboot flash boot boot-p76.img`.
- Mã nguồn: mọi thay đổi ở nhánh `feature/rust-native-userspace`;
  `git checkout main` để về bản legacy.

## 7. Pitfalls

- USB trên máy chập chờn (nghi pin/gauge báo 2%): luôn có đường quan sát thay
  thế (console ACM, màn hình, log bền trên `/opt`) trước khi flash.
- `/run` là tmpfs: log đặt ở đó sẽ mất; dùng `/opt/state`.
- Kernel 4.14: tránh syscall mới (`clone3`, `io_uring`, `openat2`, `pidfd`…).
- `libc::Ioctl` là `i32` trên aarch64-musl nhưng `c_ulong` trên x86_64-gnu:
  khai báo hằng số dạng `u32` rồi cast tại chỗ gọi.
- Đừng nhầm "binary compile được" với "tính năng chạy".
