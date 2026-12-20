# NOVA_SERVICE_MANAGER

Giai đoạn D của kế hoạch Alpine Independence: service manager Rust và các lớp
syscall nền cho mount/device/network/storage. Không thay đổi `/init` hay
rootfs đang chạy.

## 1. Thành phần

| Thành phần | File | Vai trò |
|---|---|---|
| `nova-service` (lib) | `native/crates/nova-service/src/lib.rs` | Model service, `Manager`: start/stop/restart, dependency, restart policy, timeout, status |
| `nova-serviced` | `.../src/bin/nova-serviced.rs` | Daemon: nạp cấu hình, supervise, Unix socket, signal, shutdown |
| `nova-service-cli` | `.../src/bin/nova-service-cli.rs` | Lệnh `list/status/start/stop/restart/check` gửi tới daemon |
| `nova-ipc` | `native/crates/nova-ipc` | Frame `kind: u16 | len: u32 | payload` (`Command`, `Reply`) |

Socket mặc định: `/run/nova/service.sock` (override `--socket`).

## 2. Cấu hình service

Mỗi file TOML một service (`/etc/nova/services/*.toml`), parser
`nova-config`:

```toml
[service]
name = "nova-shell"
exec = "/usr/bin/nova-shell"
args = ""
after = "nova-media"          # phụ thuộc, phải đang Running khi start
restart = "always"            # never | on-failure | always
critical = false
max_restarts = 5
restart_delay_ms = 500
timeout_ms = 0                # 0 = không giới hạn
```

- `name` bắt buộc, không chứa `/` hoặc `.`.
- `exec` bắt buộc là đường dẫn tuyệt đối.
- `after` được sort topo; thiếu dependency hoặc vòng lặp là lỗi khi nạp.
- `timeout_ms > 0`: quá hạn thì gửi SIGTERM và tính là thất bại.

## 3. Vòng đời

```
Stopped --start--> Running --exit--> Stopped / Backoff / Failed
Backoff --delay--> Running
Failed (critical) --> daemon shutdown
```

- Restart backoff: `restart_delay_ms × số lần restart`; service chạy ≥ 10 s
  được reset bộ đếm.
- Hết `max_restarts` → `Failed`.
- `stop`: SIGTERM, chờ tối đa 3 s, rồi SIGKILL; trạng thái `Stopped`.
- Health hiện tại = tiến trình còn sống (`try_wait`); probe sâu hơn để sau.

## 4. CLI

```sh
nova-service-cli [--socket PATH] list
nova-service-cli [--socket PATH] status nova-shell
nova-service-cli [--socket PATH] start nova-shell
nova-service-cli [--socket PATH] stop nova-shell
nova-service-cli [--socket PATH] restart nova-shell
nova-service-cli check native/services/shell.toml
```

## 5. Daemon

```sh
nova-serviced --config /etc/nova/services --socket /run/nova/service.sock \
              --log /run/nova-serviced.log          # foreground
nova-serviced ... --daemon                         # double-fork
```

- `SIGTERM`/`SIGINT`: dừng toàn bộ service theo thứ tự ngược, `sync()`, thoát.
- Service critical thất bại: dừng daemon.
- Log qua `nova-logging` (stderr + file).

## 6. Các lớp syscall đã thêm (Milestone 3–5, nền tảng)

| Crate | Đã có | Còn lại |
|---|---|---|
| `nova-mount` | `mount(2)`, `umount2(2)` (lazy), `ensure_mounted`, đọc mountinfo | mount namespace, remount ro/rw, kiểm tra fsck |
| `nova-device` | block/net/thermal/USB sysfs, partition, `chmod`/`chown`, parser uevent, netlink `NETLINK_KOBJECT_UEVENT` | configfs gadget, quản lý `/dev` đầy đủ |
| `nova-network` | đọc link, `set_link` (SIOCSIFFLAGS), builder rtnetlink `RTM_NEWADDR`/`RTM_NEWROUTE`, ghi resolv.conf | DHCP client/server, Wi-Fi nl80211 (wpa_supplicant vẫn là LEGACY) |
| `nova-storage` | partition `/proc/partitions`, `statvfs`, mount/unmount ext4/vfat qua kernel, I/O stats, `sync` | fsck, bảo vệ dữ liệu nâng cao |

Không có driver kernel nào được viết lại; mọi thao tác là syscall/ioctl/netlink.

## 7. Kiểm thử

- `cargo test --workspace --target x86_64-unknown-linux-gnu` → toàn bộ pass
  (service manager, mountinfo, uevent parser, netlink message builder,
  statvfs, IPC roundtrip, permissions…).
- `native/tests/service_smoke.sh` → **NOVA_SERVICE_SMOKE_PASS**: chạy thật
  `nova-serviced` + 2 service `/bin/sleep`, CLI `list/status/stop/start/
  restart`, rồi SIGTERM → log `shutting down` + `all services stopped`.
- `bash build/build_native_userspace.sh` → cross-build aarch64 musl OK:
  `nova-serviced` 436.808 B sha256 `937f1182…`, `nova-service-cli` 356.296 B
  sha256 `356955d5…`.

## 8. Giới hạn & rollback

- Đã boot thật trên máy trong nhánh native (`nova-init` + `nova-serviced` là
  PID 1/service manager của initramfs Rust, 2026-12-20); nhánh legacy Alpine
  vẫn là mặc định để rollback. Muốn dùng đại trà phải qua giai đoạn G.
- Chưa có DHCP/Wi-Fi Rust hoàn chỉnh; `wpa_supplicant`/`udhcpc` vẫn là
  `LEGACY_DEPENDENCY`.
- Chưa thay `qeaf-run`, shell hay app nào.
- Rollback: `git checkout main`; `native/` độc lập, không ghi vào rootfs.
