# Nova Native Userspace — kiến trúc

Mục tiêu dài hạn: LinuxViolet tự quản lý init, service, mount/device, network,
storage, package và recovery bằng Rust, **không phụ thuộc Alpine Linux**,
trong khi giữ nguyên kernel 4.14 và driver/firmware của Redmi Note 7 Pro
(`violet`, SM6150, aarch64).

Giai đoạn hiện tại: **B** — dựng workspace `native/` và build thử. Chưa có
binary nào thay thế `/init` hay service đang chạy.

## 1. Ranh giới

| Lớp | Thuộc dự án này | Không thay đổi |
|---|---|---|
| Kernel | Không | Linux 4.14.357, config, DTB, driver Qualcomm |
| Firmware / ADSP / modem / Wi-Fi | Không | Firmware Qualcomm trên các phân vùng hiện có |
| Init / service manager | **Có** | `/init` Alpine chỉ bị thay khi boot nhánh mới đạt nghiệm thu |
| Userspace hệ thống | **Có** | QEAF ABI/runtime, Nova Shell, Nova UI Toolkit, app hệ thống |
| Ứng dụng QEAF (.qeapp) | Không | Giữ nguyên ABI v2–v10 và `.qeapp` |

Nguyên tắc: mọi thứ gọi syscall được phép dùng Rust + Linux API; **không**
viết lại kernel driver, không đổi firmware, không đổi phân vùng.

## 2. Mô hình tiến trình

```
kernel
  └─ nova-init (PID 1)            native/crates/nova-init
       ├─ nova-serviced          native/crates/nova-service (daemon)
       │    ├─ nova-shell       (hiện có, C)
       │    ├─ qeaf-run         (ứng dụng QEAF, ABI hiện có)
       │    ├─ dropbear         (LEGACY_DEPENDENCY)
       │    ├─ wpa_supplicant   (LEGACY_DEPENDENCY)
       │    └─ ...
       ├─ nova-service-cli       (điều khiển, on demand)
       └─ recovery              (khi service bắt buộc thất bại)
```

- PID 1 chỉ làm nhiệm vụ init: mount, spawn, reap, signal, shutdown/reboot.
- Service manager chạy như tiến trình con, không được giữ PID 1.
- App/daemon bên ngoài (Dropbear, BlueZ, wpa_supplicant…) do service manager
  giám sát, đánh dấu `LEGACY_DEPENDENCY` cho tới khi có thay thế Rust.

## 3. Crate map

| Crate | Loại | Trách nhiệm | Giai đoạn |
|---|---|---|---|
| `nova-init` | bin | PID 1: mount API fs, service ordering, reap, signal, shutdown/reboot, recovery | C |
| `nova-service` | lib + `nova-serviced`, `nova-service-cli` | Vòng đời service, dependency, restart policy, timeout, health, TOML | D |
| `nova-process` | lib | Đọc `/proc`, theo dõi child/zombie, helper process | B→C |
| `nova-mount` | lib | Parsing mountinfo, mount/umount syscall layer | C |
| `nova-device` | lib | Sysfs block/net/thermal, uevent netlink, configfs gadget | D |
| `nova-ipc` | lib | Frame `kind|len|payload` giữa init, serviced và CLI | B |
| `nova-network` | lib | Interface, DHCP, route, DNS, USB RNDIS/ACM; wpa_supplicant là ngoại vi | D |
| `nova-storage` | lib | Partition, mount, ext4/vfat, userdata `/opt`, bảo vệ khi shutdown | D |
| `nova-package` | lib | `.nvpkg`: manifest, version, dependency, database, rollback | E |
| `nova-config` | lib | Parser cấu hình khai báo (TOML con) | B |
| `nova-logging` | lib | Logger có mức, stderr + file, timestamp đơn giản | B |
| `nova-security` | lib | Mô hình quyền (khớp tên quyền QEAF), kiểm tra gói | B→E |
| `nova-recovery` | lib | Command model của recovery hiện tại | E |

Quy ước phụ thuộc:

- `nova-config`, `nova-logging`, `nova-ipc`, `nova-security` là lá, không
  phụ thuộc crate khác.
- `nova-mount` ← `nova-storage`.
- `nova-device` ← `nova-network`.
- `nova-service` ← `nova-config`, `nova-logging`.
- `nova-init` ← `nova-config`, `nova-logging`, `nova-mount`, `nova-process`.
- Không có vòng phụ thuộc. Crate mới phải khai báo trong Cargo.toml workspace.

## 4. Giao ước tương thích

- **Kernel 4.14**: không dùng syscall mới hơn (`clone3`, `io_uring`,
  `openat2`, `pidfd`, `landlock`, `memfd_secret`…). Crate bên ngoài phải được
  kiểm tra syscall tối thiểu trước khi thêm.
- **ELF / libc**: target `aarch64-unknown-linux-musl`, static; không cần
  loader Alpine. Với binary động, interpreter vẫn là
  `/lib/ld-musl-aarch64.so.1` và musl do dự án tự quản lý.
- **QEAF ABI v2–v10**: không sửa `qeaf_api.h`/`qeaf_native_abi.h` trong dự án
  này; mirror ở `tools/qeaf/include` là nguồn đồng bộ.
- **Dữ liệu người dùng**: không format, repartition hoặc ghi `/opt` trên máy
  thật trong phát triển; test dùng ảnh loopback.

## 5. Mô hình triển khai

Hai nhánh rootfs song song, không ghi đè:

```
rootfs/
├── legacy-alpine/   # hệ thống hiện tại, giữ nguyên để rollback
└── nova-native/     # userspace Rust, chỉ dùng khi boot thử đạt
```

- Build `nova-native` tạo initramfs riêng; boot image thử nghiệm chỉ flash
  khi có xác nhận của người dùng.
- `legacy-alpine` và ảnh boot hiện tại luôn giữ lại.
- Chọn nhánh bằng biến build (`NOVA_ROOTFS=nova-native`), mặc định vẫn là
  `legacy-alpine`.

## 6. Lộ trình

| Giai đoạn | Nội dung | Trạng thái |
|---|---|---|
| A | Kiểm toán Alpine | XONG (`docs/ALPINE_INDEPENDENCE_AUDIT.md`) |
| B | Workspace Rust + build thử | XONG |
| C | `nova-init` thay PID 1 trong initramfs thử | XONG phần lõi (namespace test); chưa thay PID 1 trên máy |
| D | Service/mount/device/network/storage | XONG nền tảng: service manager + syscall layer; DHCP/Wi-Fi Rust còn lại |
| E | Package manager + recovery | XONG nền tảng: `nova-pkg` (.nvpkg) + `nova-recovery`; chưa nối vào boot |
| F | Initramfs không Alpine | XONG build + verify offline; chưa boot thử |
| G | Test tích hợp, boot thật, rollback | Boot native GUI XONG trên máy (2026-12-20); backup rollback đã verify |
