# NATIVE_BUILD_GUIDE

Build userspace Rust của Nova Native trên Ubuntu/WSL, **không** cần Alpine
SDK, `apk`, hay repository Alpine.

## 1. Yêu cầu

- Ubuntu/WSL x86_64 (hoặc máy Linux tương đương).
- `rustup` + toolchain stable.
- Target Rust:

  ```sh
  rustup target add aarch64-unknown-linux-musl
  ```

- `cargo`, `rustc`, `sha256sum`.
- Không cần `aarch64-linux-gnu-gcc` cho `native/` (rust-lld tự link musl);
  toolchain C aarch64 chỉ dùng cho phần legacy C nếu build lại rootfs cũ.
- Không cần mạng sau khi target đã cài: workspace hiện **không có dependency
  ngoài** (chỉ `std`).

## 2. Build

Từ thư mục gốc repo:

```sh
# Test host x86_64 + cross build aarch64 musl + manifest:
bash build/build_native_userspace.sh
```

Hoặc thủ công:

```sh
cd native
cargo test --workspace                 # host tests
cargo build --target aarch64-unknown-linux-musl --release
cargo build --release                 # dùng target trong .cargo/config.toml
```

Biến môi trường:

| Biến | Mặc định | Ý nghĩa |
|---|---|---|
| `NATIVE_TARGET` | `aarch64-unknown-linux-musl` | Target ARM64 |
| `NATIVE_PROFILE` | `release` | `debug` hoặc `release` |
| `NATIVE_OUT` | `out/native` | Nơi chép binary + manifest |
| `NATIVE_HOST_TESTS` | `1` | `0` để bỏ qua test host |

## 3. Artifact

```
out/native/release/
├── nova-init
├── nova-serviced
├── nova-service-cli
└── BUILD_MANIFEST.txt
```

`BUILD_MANIFEST.txt` ghi ngày, target, profile, phiên bản `rustc`/`cargo`,
git commit/nhánh, `alpine_packages=none`, và sha256 + kích thước từng binary.

## 4. Kiểm tra

```sh
file out/native/release/nova-init          # ELF 64-bit ARM aarch64, static
readelf -l out/native/release/nova-init | grep interpreter || true
native/target/aarch64-unknown-linux-musl/release/nova-init --version
native/target/aarch64-unknown-linux-musl/release/nova-init --check
```

`--check` chỉ đọc `/proc`, `/sys`, `/dev` và file cấu hình; không thay đổi hệ
thống.

## 4.1 Initramfs và boot image thử nghiệm (giai đoạn F)

Sau khi có artifact Rust:

```sh
bash build/build_native_initramfs.sh   # -> out/native/initramfs-nova-native.cpio.lzma
bash build/build_native_boot.sh        # -> out/boot-nova-native.img (có verify offline)
```

- Initramfs gồm 7 binary Rust static musl (`nova-init`, `nova-serviced`,
  `nova-service-cli`, `nova-console`, `nova-ui`, `nova-pkg`, `nova-recovery`),
  `/init` → `nova-init`, `/etc/nova/init.toml`, các thư mục chuẩn và device
  node `console/null/zero`. **Không** có minirootfs, `apk`, BusyBox hay file
  Alpine.
- `nova-init` dựng USB gadget ACM qua configfs và chạy `nova-console` trên
  `/dev/ttyGS0` (COM port trên PC): lệnh `help/status/log/mounts/poweroff/
  reboot/exit`. Đồng thời vẽ dải màu trạng thái lên `/dev/fb0` (xanh = chạy,
  vàng = có mount lỗi) để boot thử có phản hồi trực quan.
- `nova-ui` là launcher tối giản trên `/dev/fb0` (Services / Log / Reboot /
  Power off) đọc cảm ứng trực tiếp qua evdev; preview trên host bằng
  `nova-ui --preview out.ppm [--screen services|log]`.
- musl duy nhất là libc đi kèm Rust target `aarch64-unknown-linux-musl`
  (self-contained); manifest initramfs ghi phiên bản rustc/cargo, git và
  sha256 của `libc.a` + từng binary.
- Boot image dùng cùng template/kernel/dtb đã build ở `/root/build`
  (override `NATIVE_KERNEL`, `NATIVE_DTB`, `NATIVE_BOOT_TEMPLATE`), output
  riêng `out/boot-nova-native.img`; script verify header v2, cmdline và so
  ramdisk nhúng byte-for-byte với initramfs.
- Nhánh legacy vẫn là mặc định: `build/make_rootfs.sh` + `build/build_boot.sh`
  không bị sửa; chỉ chạy script `build_native_*` khi muốn thử nhánh mới.

Artifact của lần chạy: hash và kích thước thay đổi mỗi lần build, nên tài
liệu không chép hash cố định. Đọc `out/native/*.sha256`, `*.manifest.txt` và
entry CHANGELOG tương ứng để tra bản đã dựng.

### 4.1.1 Bản GUI: shell VQGraphies + QEAF runtime

`NATIVE_GUI=1` đóng thêm `nova-shell`, `qeaf-run`, `qeaf-verify`, font hệ
thống, store preload và chạy shell thay cho launcher tối giản. `qeaf-install`
luôn được build vào Nova Native: Nova Files gọi `/usr/bin/qeaf-install` để
cài `.qeapp`/`.vqea`; binary Rust này thay script shell dựa vào `unzip`,
`sha256sum` và các tiện ích Alpine. Không có file Alpine nào trong ảnh; các
binary C là static (kiểm tra `readelf` không có
interpreter) nhưng hiện do pipeline legacy build - đây là bước chuyển tiếp
trước khi tự quản lý musl.

```sh
NATIVE_GUI=1 bash build/build_native_initramfs.sh
NATIVE_INITRAMFS=$PWD/out/native/initramfs-nova-native-gui.cpio.lzma \
NATIVE_BOOT_OUT=$PWD/out/boot-nova-native-gui.img \
    bash build/build_native_boot.sh
```

Lần chạy: xem `out/native/initramfs-nova-native-gui*.sha256` và CHANGELOG
(hash thay đổi mỗi build).

Chưa mount userdata `/opt` trong ảnh test nên app/state của shell dùng mặc
định; ảnh thật sẽ mount `/opt` ở giai đoạn storage.

### 4.1.2 MTP/PTP, Bluetooth, Wi-Fi, loa/mic — viết lại bằng Rust

Toàn bộ userspace của các subsystem này trong ảnh native giờ là binary Rust
static musl (không còn C helper của bản legacy):

- **USB mode / Windows enumeration:** `usb-mode` (Rust, `nova-network`) thay
  script `/usr/bin/usb-mode` (CLI `charge|tether|debug|mtp|ptp|boot`).
  `nova_device::usb` dựng gadget configfs (RNDIS/ACM hoặc FunctionFS), sửa lỗi
  unbind UDC ghi rỗng → `"\n"`, và `nova-init` dùng `usb::boot_mode()` để
  mode đã lưu trong `/opt/state/usb_mode` thắng config mặc định.
  Trong initramfs binary Rust nằm ở `/usr/bin/usb-mode.bin`, còn
  `/usr/bin/usb-mode` là wrapper `#!/bin/sh` + `exec ... "$@"` để shell VQE
  (gọi `sh /usr/bin/usb-mode boot` khi resume sau screen-off/deep-sleep) bind
  lại UDC đúng; nếu để ELF trực tiếp, `dash` không chạy được và USB mất sau
  khoảng 30 s.
- **MTP/PTP responder:** `nova-mtp` (Rust, `nova-storage/src/bin/nova-mtp.rs`)
  thay `/usr/bin/mtp-responder`: giao thức MTP/PTP (GetDeviceInfo, storage,
  object tree, SendObject/GetObject/GetPartialObject, folder creation, device
  prop battery) qua `--pipe` hoặc FunctionFS `--ffs /dev/ffs-mtp`. Gadget dùng
  VID/PID `0x18d1:0x4ee1` (MTP) / `0x18d1:0x4ee2` (PTP), cây `/opt/storage`
  có `Documents/Downloads/Videos`, symlink `Music` → `/opt/music`,
  `Pictures` → `/opt/state/DCIM`. Windows nhận thiết bị qua FunctionFS
  descriptors MTP class 6/1/1 do `nova-mtp` ghi.
- **Bluetooth:** `nova-btattach` (Rust, thay C `btattach`) dò 115200/3 Mbaud,
  `HCI_Reset`, `TIOCSETD N_HCI` + `HCIUARTSETPROTO QCA`; service
  `[service.btattach]` chạy `/usr/bin/nova-btattach /dev/ttyHS0`.
  `bluetoothctl` (Rust, MGMT socket + L2CAP) thay BlueZ `bluetoothctl` cho các
  lệnh shell dùng: `show`, `devices`, `--timeout N scan on`, `connect`,
  `pair`, `disconnect`, `info`, `power on|off`, `trust`, `remove`; cache
  thiết bị ở `/opt/state/bluetooth_devices`. `hardware.rs` liên kết firmware
  `/modem/image/*` → `/lib/firmware`, `qca/*` + `crbt*`/`crnv*` →
  `/lib/firmware/qca`, `/btfw/image` → `qca` và unblock rfkill BT.
- **Wi-Fi:** `nova-qrtr-ns` (Rust, thay C `qrtr-ns`) giữ namespace
  QRTR/lookup/relay với log `server svc=69 inst=1 node=0 port=...`;
  `nova-wlfwprobe` + `nova_network::qrtr::wlfw_download_bdf()` (Rust, thay C
  `wlfwprobe`) đăng ký indication, upload `bdwlan.bin` theo TLV BDF, gửi cal
  report và chờ FW-ready; `nova-wifid` gọi trực tiếp Rust WLFW client;
  `wpa_cli` (Rust, control socket `SOCK_DGRAM` đúng chuẩn wpa_ctrl) thay C `wpa_cli` cho shell;
  `wifi-join`, DHCP client/server, `nova-netd`, `nova-wifid` đều Rust.
  `wpa_supplicant` (upstream 2.11 build musl/zig, không Alpine), `rmtfs`,
  `tqftpserv`, `pd-mapper` vẫn là daemon upstream tự build (khai báo trong
  manifest/audit, không phải Alpine package).
- **Loa / mic:** `nova-audio-route` và `audio-route` (Rust) thay script
  `tinymix`: đọc/ghi mixer qua `SNDRV_CTL_IOCTL_ELEM_*`, resolve enum name
  (`AIF1_PB`, `SWR_MIC`, `ADC0`, `KHZ_48`, ...), route tai nghe WCD937x,
  loa TAS2563 (`PRI_MI2S_RX`, `Configuration`, `Amp Output Level`), mic AMIC1
  (`TX DEC0 MUX`, `TX SMIC MUX0`, `ADC1 Volume`, `TX_DEC0 Volume`);
  service `[service.audio-route]` chạy `/usr/bin/audio-route` sau ADSP boot;
  `nova-aplay` (Rust PCM/mixer/WAV) phát/ghi file hoặc tone. Ảnh native có
  thêm `aplay`/`arecord` (Rust thay `alsa-utils`, dùng bởi Nova AI, media-rs,
  Music, keyboard voice) và `volume-set` (Rust giữ CLI/state files, PA
  headroom + call gain; `aplay` scale S16 theo `volume_state` cho
  `default`/`ring`/`alarm`).
- **Firmware aliases / modem-ADSP-WiFi:** `hardware.rs` tạo
  `/lib/firmware/image` → `/modem/image`, `/lib/firmware/modem_pr` →
  `/modem/image/modem_pr`, workaround `subsystem_restart`, link
  `/dev/qcom_rmtfs_uio1`; `nova-netd` bật `lo` + `127.0.0.1/8`; `nova-wifid`
  chờ `/dev/subsys_modem` 30 s, chờ WLFW svc 69 tối đa 120 s, retry
  `/dev/wlan ON`; image tạo `/readwrite` cho `tqftpserv`. Native build only
  bundles files from `rootfs-overlay/lib/firmware`; modem/Bluetooth blobs come
  from the phone's official read-only partitions at runtime, never from the
  legacy rootfs.
- **Kiểm tra nhanh:**

  ```sh
  cargo test --workspace --target x86_64-unknown-linux-gnu   # native/
  MTP_BIN=native/target/x86_64-unknown-linux-gnu/debug/nova-mtp \
      python3 tools/mtp/test_mtp.py                           # PASS mtp-responder
  bash native/tests/boot_rehearsal.sh                         # NOVA_BOOT_REHEARSAL_PASS
  bash build/build_native_userspace.sh
  NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 \
    NATIVE_INITRAMFS_OUT=$PWD/out/native/initramfs-nova-native-full.cpio.lzma \
    bash build/build_native_initramfs.sh
  NATIVE_INITRAMFS=$PWD/out/native/initramfs-nova-native-full.cpio.lzma \
  NATIVE_BOOT_OUT=$PWD/out/boot-nova-native-full.img \
    bash build/build_native_boot.sh
  ```

## 4.2 Boot rehearsal và boot thử thiết bị (giai đoạn G)

Rehearsal trên host (không đụng thiết bị): chạy `/init` đã stage như **PID 1 của
PID+mount namespace**, mount API fs (bỏ qua mục đã có), khởi động
`nova-serviced`, rồi dừng sau 1,5 giây bằng SIGTERM:

```sh
bash native/tests/boot_rehearsal.sh
# -> NOVA_BOOT_REHEARSAL_PASS
```

Boot thử trên máy thật **chỉ sau khi người dùng xác nhận rõ ràng**. Bản sao
lưu rollback đã lấy từ thiết bị (chỉ đọc):

```
D:\backups\violet-pre-nova-native-20261219-141354\
├── boot-p76.img        sha256 231eee0504a98c167248f3afdd9754641fa7d0e3526d6543d1d81480fcd4440c
├── recovery-p77.img    sha256 92632b81f2b56d455dc37946eb133c4f34a8e669f0f7ef609ea0df0acda10744
├── misc-p50.img        sha256 9c2c7c8e810d97d5fa4206b867cfc8c30118eb3f01c63ca76a2a593267a74aae
├── SHA256SUMS.txt
└── device-info.txt
```

Quy trình boot thử (nhánh thử nghiệm): flash `out/boot-nova-native.img` vào
`boot` (p76), reboot, đọc serial console; rollback bằng recovery (p77 vẫn
nguyên) hoặc fastboot với `boot-p76.img`. Initramfs thử nghiệm hiện **chưa
có UI/shell/network**, nên màn hình sẽ trống - chỉ serial log chứng minh
init chạy. Không flash nếu chưa có xác nhận của người dùng.

## 5. Chạy trên thiết bị (khi có giai đoạn C)

- Chưa có bước nào trong giai đoạn B chạm vào máy thật.
- Sau này binary được chép vào initramfs thử nghiệm, **không** ghi đè
  `/init` hiện tại; boot nhánh `nova-native` bằng ảnh riêng.
- Không flash khi chưa có xác nhận của người dùng.

## 6. Rollback

- `native/` là thư mục mới; xoá hoặc bỏ khỏi build là quay lại trạng thái cũ.
- `build/build_native_userspace.sh` chỉ ghi `out/native/`, không đụng
  `out/boot-novalinux.img`, `out/recovery-novalinux.img` hay `/root/build`.
- Nhánh phát triển: `feature/rust-native-userspace`; `main` vẫn là bản đang
  chạy. `git checkout main` là rollback mã nguồn.
