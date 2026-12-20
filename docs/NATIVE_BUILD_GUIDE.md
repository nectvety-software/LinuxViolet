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

Artifact của lần chạy ghi nhận:

```
initramfs-nova-native.cpio.lzma  436.631 B  sha256 c69a4efa87bd384bbfceb452ba5e0559cdc27acfe0bc3cd0fc8efd7251940d8d
boot-nova-native.img         20.004.864 B  sha256 7f8e44dff1e95efc6f41687257f770faa5bc5062010b20eb33199d19978eb0e7
embedded ramdisk sha256     c69a4efa87bd384bbfceb452ba5e0559cdc27acfe0bc3cd0fc8efd7251940d8d
```

(Hash đổi mỗi lần build; manifest cạnh artifact ghi bản mới nhất.)

### 4.1.1 Bản GUI: shell VQGraphies + QEAF runtime

`NATIVE_GUI=1` đóng thêm `nova-shell`, `qeaf-run`, `qeaf-verify`, font hệ
thống, store preload và chạy shell thay cho launcher tối giản. Không có file
Alpine nào trong ảnh; các binary C là static (kiểm tra `readelf` không có
interpreter) nhưng hiện do pipeline legacy build - đây là bước chuyển tiếp
trước khi tự quản lý musl.

```sh
NATIVE_GUI=1 bash build/build_native_initramfs.sh
NATIVE_INITRAMFS=$PWD/out/native/initramfs-nova-native-gui.cpio.lzma \
NATIVE_BOOT_OUT=$PWD/out/boot-nova-native-gui.img \
    bash build/build_native_boot.sh
```

Lần chạy ghi nhận:

```
initramfs-nova-native-gui.cpio.lzma  1.593.063 B  sha256 21544ee6bb615e3fab60ab068916f38dbd44844d75a66b33ea69fd972fc1a0c6
boot-nova-native-gui.img         21.159.936 B  sha256 d49e523f2433413e21fd0ad89944c386a90a9c82e90d89ed2f4b038f1eeaf86c
```

Chưa mount userdata `/opt` trong ảnh test nên app/state của shell dùng mặc
định; ảnh thật sẽ mount `/opt` ở giai đoạn storage.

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
