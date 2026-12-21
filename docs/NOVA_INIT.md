# NOVA_INIT

`nova-init` là PID 1 viết bằng Rust cho LinuxViolet, nguồn ở
`native/crates/nova-init`. Giai đoạn C hoàn thiện phần lõi và đã boot thật
trong initramfs `nova-native` (2026-12-20); nhánh legacy Alpine vẫn là mặc
định để rollback.

## 1. Chế độ chạy

```sh
nova-init --check                  # chẩn đoán chỉ-đọc (mặc định /etc/nova/init.toml)
nova-init --check --config FILE
nova-init --test --config FILE --exit-after 1500 [--no-mount]
nova-init --allow-pid1 [--mount]    # PID 1 thật (chỉ trong initramfs thử nghiệm)
```

- `--test`: chạy như tiến trình thường, có thể kết thúc bằng `--exit-after`,
  không reboot. Dùng cho host test và namespace test.
- Không phải PID 1 mà không có `--test` → từ chối (exit 2).
- Là PID 1 mà không có `--allow-pid1` → từ chối (exit 2); `/init` hiện tại
  không bị đụng tới. Initramfs native có marker `/etc/nova/allow-pid1` (và
  hỗ trợ env `NOVA_INIT_ALLOW_PID1=1`) để kernel gọi `/init` không tham số
  vẫn chạy được; môi trường phát triển vẫn cần cờ tường minh.
- `--check` chỉ đọc `/proc`, `/sys`, `/dev`, file cấu hình và in thứ tự
  service dự kiến.

## 2. Cấu hình

Định dạng TOML con (`native/crates/nova-config`): `[section]`, `key = value`,
`#` comment.

```toml
[init]
log = "/run/nova-init.log"     # tuỳ chọn: ghi thêm ra file
hostname = "violet-linux"     # tuỳ chọn
mount = true                  # mặc định true khi là PID 1
shutdown_timeout_ms = 3000    # chờ SIGTERM trước khi SIGKILL
recovery = "/usr/bin/nova-shell"  # tuỳ chọn: chạy khi service critical chết
splash = true                 # vẽ dải trạng thái lên /dev/fb0
usb_console = true            # dựng USB ACM gadget cho nova-console

[service.nova-shell]
exec = "/usr/bin/nova-shell"
args = ""
after = ""                    # phụ thuộc, cách nhau bởi dấu phẩy/khoảng trắng
restart = "always"            # never | on-failure | always
critical = false
max_restarts = 5
restart_delay_ms = 500
```

- `exec` bắt buộc là đường dẫn tuyệt đối.
- `after` phải trỏ tới service có trong cùng file; thiếu hoặc vòng lặp là lỗi
  khởi động (không tự ý bỏ qua).
- `restart` mặc định `on-failure`.
- Mẫu: `native/configs/init.toml`, `native/services/shell.toml`.

## 3. Vòng đời service

```
Pending --spawn--> Running --exit--> Stopped        (restart = never, exit 0)
                              |--> Backoff --delay--> Running
                              |--> Failed         (hết max_restarts / critical)
Running --exit lỗi--> Backoff / Failed
Failed (critical) --> recovery command --> shutdown
```

- Thứ tự khởi động: topological sort theo `after` (Kahn).
- Backoff: `restart_delay_ms × số lần restart`.
- Service chạy ≥ 10 giây thì bộ đếm restart được đặt lại.
- Hết `max_restarts` → `Failed`; nếu `critical = true` → chạy `recovery`.

## 4. Signal, reap và shutdown

- Đăng ký handler cho `SIGTERM`, `SIGINT`, `SIGCHLD`; handler chỉ set atomic
  flag, vòng lặp chính xử lý.
- Reap bằng `waitpid(-1, WNOHANG)`: trẻ con do init sinh ra được khớp theo pid,
  tiến trình mồ côi được reparent về PID 1 cũng được reap (không zombie).
- `SIGTERM`/`SIGINT`: gửi `SIGTERM` cho mọi service, chờ tới
  `shutdown_timeout_ms`, `SIGKILL` phần còn lại, `sync()`.
- PID 1 thật sau khi shutdown gọi `reboot(RB_POWER_OFF)`; chế độ `--test`
  không reboot.
- Recovery: nếu service critical thất bại và có `recovery`, chạy lệnh đó;
  khi lệnh recovery thoát, init dừng máy (test trả exit code 1).

## 5. Mount API filesystem

`/proc` (proc), `/sys` (sysfs), `/dev` (devtmpfs, fallback tmpfs khi ENODEV),
`/dev/pts` (devpts), `/run` và `/tmp` (tmpfs). Mục nào đã mount thì bỏ qua;
`/dev/ptmx` được tạo symlink tới `pts/ptmx` nếu thiếu. Mọi thao tác là syscall
`mount(2)` qua `libc`, không gọi shell.

## 6. Log

`nova-logging`: `[giây.mili] LEVEL message` ra stderr và file `init.log` nếu
cấu hình. Các mốc: start, mount, hostname, thứ tự service, start/exit/restart,
recovery, shutdown.

## 7. Kiểm thử

Host (x86_64 WSL/Ubuntu):

```sh
cd native
cargo test --workspace --target x86_64-unknown-linux-gnu
cargo build --target x86_64-unknown-linux-gnu --bin nova-init
bash tests/init_smoke.sh
```

`init_smoke.sh` kiểm tra: dependency order (`first` trước `second`), restart
backoff + `restart limit reached`, service lỗi được ghi nhận, graceful
`SIGTERM` → `shutdown requested by signal` + `services stopped, filesystems
synced`, recovery hook (`/bin/true`) → exit code 1.

Namespace PID 1 (không đụng hệ thống thật):

```sh
unshare -m -p -f --mount-proc \
  bash -c 'exec native/target/x86_64-unknown-linux-gnu/debug/nova-init \
           --allow-pid1 --test --mount --config native/tests/init-mount.toml \
           --exit-after 300'
```

Kết quả đã chạy: log `pid=1 pid1=true`, mount API fs `failed=0`, shutdown sạch.

Cross build ARM64:

```sh
bash build/build_native_userspace.sh
```

## 7.1 Màn hình logo → log → home

Khi `[init] boot_log = true` (mặc định trong initramfs native), `nova-init` vẽ
lên DRM trước khi chạy service:

1. **Logo** (`boot_logo_ms`, mặc định 500 ms): badge “N”, `NovaLinux`,
   `Nova Native Userspace`.
2. **Log kiểu terminal** (`boot_log_ms`, mặc định 1200 ms): các dòng thật của
   lần boot - mount API fs, userdata `/opt`, USB mode/cable, trạng thái các
   subsystem Qualcomm (adsp/modem/cdsp…), danh sách service theo thứ tự.
3. **Handoff**: `nova-init` nhả DRM master và đóng framebuffer, sau đó shell
   VQGraphies tiếp quản màn hình → home.

Nếu không có display, bước này chỉ ghi cảnh báo vào log và boot tiếp. Đặt
`boot_log = false` để quay lại chỉ có dải màu `splash`.

## 8. An toàn & rollback

- Không thay `/init`, không sửa rootfs, không flash trong giai đoạn C.
- `nova-init` từ chối PID 1 nếu thiếu `--allow-pid1`.
- Rollback: `git checkout main`; `native/` là thư mục độc lập, build artifact
  nằm dưới `out/native/` (đã gitignore).

## 9. Giới hạn còn lại

- Chưa có control socket/CLI để start/stop service động (giai đoạn D).
- Chưa mount configfs/USB gadget, chưa quản lý network/storage (D).
- Chưa thay PID 1 trên thiết bị; cần initramfs `nova-native` và boot thử
  (giai đoạn F) trước khi có thể nghiệm thu trên Redmi Note 7 Pro.
- Recovery hiện chỉ là lệnh người dùng cấu hình, chưa phải UI recovery.
