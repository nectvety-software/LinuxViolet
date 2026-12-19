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
