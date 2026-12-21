# ALPINE_INDEPENDENCE_AUDIT

Giai đoạn A của kế hoạch **LinuxViolet – Alpine Independence & Rust Native
Userspace**: kiểm toán các phụ thuộc Alpine, ghi lại hợp đồng hành vi hiện tại
và đề xuất cách thay thế. **Giai đoạn này không đổi mã nguồn, không đổi
kernel/DTB/firmware/boot image, không flash thiết bị.**

- Nhánh phát triển: `feature/rust-native-userspace` (tạo từ `main` tại
  `c116e59`, giữ nguyên `main` và bản boot đang chạy).
- Thiết bị: Redmi Note 7 Pro (`violet`), Qualcomm SM6150, ARM64, kernel
  Linux 4.14.357, Android Boot Image Header v2, rootfs là initramfs
  Alpine-derived.
- Ngày kiểm toán: 2026-12-19.

## 0. Tóm tắt

LinuxViolet hiện là **Alpine 3.25.0 aarch64 minirootfs + overlay NovaLinux**
trên nhánh legacy. Từ 2026-12-20, nhánh `feature/rust-native-userspace` đã
boot **Nova Native Userspace** (Rust) trên máy thật **không có file Alpine
nào**: `nova-init` là PID 1, service manager, userdata mount bằng GPT Rust,
Dropbear tự build từ upstream với musl/zig, và shell VQGraphies chạy trên nền
đó. Nhánh legacy vẫn được giữ làm mặc định để rollback.

Điểm mạnh đã có: `nova-drives` (Rust), `nova-music-player`/`nova-video`/
`nova-livewall` (Rust), `nova-ui-rs`, `firefox-rs` đã là thành phần native
Rust, build bằng Cargo cho `aarch64-unknown-linux-musl`.

Kết luận: nhánh native **đã loại bỏ Alpine khỏi initramfs đang boot**; các
daemon còn thiếu (BlueZ, ALSA/BlueALSA, eSpeak, wpa_supplicant) chưa có bản
Rust và được giữ `LEGACY_DEPENDENCY` hoặc phải build từ source upstream với
musl của dự án. Nhánh legacy chỉ còn để rollback.

## 1. Phương pháp

1. Đọc `build/make_rootfs.sh`, `build/make_recovery.sh`, `rootfs-overlay/init`,
   `rootfs-overlay-recovery/init`, toàn bộ script trong hai overlay.
2. Đối chiếu `docs/BUILD_SYSTEM.md`, `docs/ARCHITECTURE.md`, `docs/novalinux.md`.
3. Kiểm tra các gói APK đã tải trong `/root/build/dl`, `wlan-pkgs`, các binary
   `out/` được cài vào rootfs.
4. Phân loại: có thể port sang Rust, nên gọi syscall/Linux API, nên giữ công
   cụ chuyên dụng, hoặc chưa thể thay thế.
5. **Không** chạy thay đổi nào trên thiết bị. Không format, không mount ghi
   userdata thật, không flash.

## 2. Nguồn phụ thuộc Alpine (build-time)

| Thành phần | Bằng chứng | Vai trò | Hợp đồng cần giữ | Giải pháp Rust | Rủi ro | Kiểm thử | Trạng thái |
|---|---|---|---|---|---|---|---|
| Alpine minirootfs 3.25.0 aarch64 | `build/make_rootfs.sh:30`, `build/make_recovery.sh:36`; sha256 `d5b86450b26f7c28fd3a9384615e5b7054d1fb16addcabd8444478598dfb7672` (bản trong `/root/build/dl`) | Base userspace: musl, BusyBox, apk-tools, baselayout, thư mục chuẩn | Có `/bin/sh`, `/bin/busybox`, `/lib/ld-musl-aarch64.so.1`, `/etc/passwd`, `/etc/{shadow,group}`, các thư mục FHS | `native/` tự dựng staging rootfs từ artifact Cargo + configs; musl upstream do dự án tự quản lý (xem §7) | Cao: thiếu applet/lệnh nào là boot hỏng | So sánh danh sách file, boot thử initramfs nhánh `nova-native`, giữ `legacy-alpine` để rollback | NOT_STARTED |
| Kho Alpine main/community | `make_rootfs.sh:10,59`; `make_recovery.sh:11` | Nguồn tải APK | Không truy cập Alpine repository trong build mới | Manifest + checksum trong `native/` | Cao nếu thiếu nguồn gói | Build từ Ubuntu/WSL sạch, không `apk add` | NOT_STARTED |
| apk-tools (`apk`) | Có trong minirootfs; không gọi `apk add` trong script hiện tại, gói được giải nén bằng `tar -xzf` | Quản lý gói của base | Không dùng `apk` ở build/runtime mới | `nova-pkg` (Milestone 6) | Trung bình | `grep -r apk` phải rỗng trong build script mới | NOT_STARTED |
| dropbear APK | `make_rootfs.sh:14-22`, `make_recovery.sh:19-28` | SSH server | `/usr/sbin/dropbear`, `-R -p 22`, authorized keys `/etc/dropbear` | Giữ Dropbear như `LEGACY_DEPENDENCY` đóng gói độc lập; có thể port SSH sau | Trung bình | SSH từ PC vào máy qua USB/RNDIS | LEGACY_DEPENDENCY |
| zlib, utmps-libs, skalibs-libs, busybox-extras, zip APK | `make_rootfs.sh:22`, `make_recovery.sh:28` | Thư viện chạy + applet `udhcpd` + `zip` | `udhcpd` cấp DHCP USB; `zip` cho installer | `nova-net` DHCP server; Rust zip crate hoặc giữ `zip` | Trung bình | DHCP lease trên USB; zip test | NOT_STARTED |
| BlueZ + D-Bus + glib APK | `make_rootfs.sh:40-45` | Bluetooth stack | `bluetoothd`, `bluetoothctl`, `btmgmt`, D-Bus system bus | Giữ `LEGACY_DEPENDENCY`; driver Bluetooth vẫn là kernel | Cao (phụ thuộc firmware WCN3990) | `btmgmt info`, pairing khi có controller | LEGACY_DEPENDENCY |
| ALSA/BlueALSA/mpg123/tinyalsa/espeak APK | `make_rootfs.sh:61-81` | Âm thanh, A2DP, TTS, codec | `libasound.so.2`, `bluealsad`, `mpg123`, `tinymix`, `espeak-ng` | Giữ `LEGACY_DEPENDENCY`; đóng gói độc lập khỏi Alpine | Cao | `aplay`, nhạc qua BT, TTS tiếng Việt | LEGACY_DEPENDENCY |
| musl APK / loader | `make_rootfs.sh:222-227` | `/lib/ld-musl-aarch64.so.1` cho C binary động | Loader musl tương thích kernel 4.14 | Dùng musl upstream tự build hoặc static Rust; **không** lấy qua apk | Cao | `readelf -l`, chạy binary trên máy | IN_PROGRESS |
| Zig toolchain | `make_rootfs.sh:202-218` | Link musl cho nova-video/whisper | Không bắt buộc nếu dùng Cargo target musl | Cargo `aarch64-unknown-linux-musl` | Trung bình | Build lặp lại trên WSL sạch | NOT_STARTED |
| wlan-pkgs/wproot (`wpa_supplicant`, `wpa_cli`, `iw`, libnl, libssl, libdbus…) | `make_rootfs.sh:449-460`; binary ELF musl, interpreter `/lib/ld-musl-aarch64.so.1` | Wi-Fi userland | `wpa_supplicant -D nl80211`, `wpa_cli status`, `iw`, `udhcpc` | Giữ `wpa_supplicant`/`iw` là `LEGACY_DEPENDENCY` (hoặc Rust `nl80211` sau); DHCP/DNS sang `nova-network` | Cao | Bật Wi-Fi, join mạng, DHCP, SSH qua Wi-Fi | LEGACY_DEPENDENCY |

## 3. Runtime base và shell khởi động

### 3.1 PID 1 hiện tại

`rootfs-overlay/init` (473 dòng, `#!/bin/sh`).

| Hạng mục | Bằng chứng | Hợp đồng | Rust thay thế | Trạng thái |
|---|---|---|---|---|
| Shell PID 1 | `init:1` | Chạy bằng BusyBox ash, không có job control đầy đủ | `nova-init` (Milestone 1) | NOT_STARTED |
| Mount API filesystem | `init:5-12` (`mount -t proc/sysfs/devtmpfs/devpts/tmpfs/tmpfs`) | `/proc`, `/sys`, `/dev`, `/dev/pts`, `/tmp`, `/run`, `/run/lock` | `nova-mount` + syscalls `mount(2)` | NOT_STARTED |
| Hostname | `init:13` (`/bin/busybox hostname`) | `violet-linux` | `nova-init` gọi `sethostname(2)` | NOT_STARTED |
| USB gadget | `init:145-168` | configfs `g1`, RNDIS + ACM, UDC bind | `nova-device`/`nova-network` (configfs writer) | NOT_STARTED |
| DHCP server USB | `init:178-183` (`busybox-extras udhcpd`) | Cấp IP cho PC qua RNDIS | `nova-network` DHCP server | NOT_STARTED |
| Serial getty | `init:189-191` (`busybox getty`) | Console ACM | Giữ BusyBox/getty hoc `nova-getty` | NOT_STARTED |
| SSH giám sát | `init:194-200` (`dropbear`, `netstat`) | SSH luôn sống | `nova-service` quản lý Dropbear | NOT_STARTED |
| Mount userdata `/opt` | `init:202-226` (`gptnames`, `mount -t ext4`) | GPT → phân vùng userdata; mount rw; preload app | `nova-storage` + `nova-device` | NOT_STARTED |
| Khôi phục RTC | `init:209-215` (`date -u -s`) | Đọc `/opt/state/time` khi `time_auto` | `nova-init` gọi `clock_settime(2)` | NOT_STARTED |
| microSD watcher | `init:234-255` (`mount exfat/vfat`) | Tự mount thẻ khi cắm | `nova-storage` + netlink uevent | NOT_STARTED |
| Firmware modem/BT | `init:257-309` (mount vfat, symlink) | Đưa firmware vào `/lib/firmware` | `nova-device`/`nova-mount` | NOT_STARTED |
| D-Bus | `init:316-322` (`dbus-uuidgen`, `dbus-daemon`) | System bus cho BlueZ | Giữ `dbus-daemon` `LEGACY_DEPENDENCY` hoặc dịch vụ Rust IPC | LEGACY_DEPENDENCY |
| Bluetooth daemon | `init:340-350` (`btattach`, `bluetoothd`) | HCI line discipline | Giữ `LEGACY_DEPENDENCY` | LEGACY_DEPENDENCY |
| BlueALSA | `init:352-358` | A2DP source | Giữ `LEGACY_DEPENDENCY` | LEGACY_DEPENDENCY |
| ADSP/CDSP boot | `init:360-380` (sysfs `boot_adsp`, `boot_cdsp`) | Nạp firmware âm thanh/camera | `nova-device` ghi sysfs | NOT_STARTED |
| Audio route/probe | `init:388-400` | Route mixer WCD937x | Giữ script/ALSA tới khi có Rust mixer | NOT_STARTED |
| llama-server, nova-mcp, nova-media | `init:402-437` | AI/MCP/media daemon | `nova-service` quản lý; giữ binary hiện tại | NOT_STARTED |
| Touch UI shell giám sát | `init:439-466` (`while true; nova-shell`) | Shell là launcher duy nhất, restart khi chết | `nova-service` + `nova-init` supervise | NOT_STARTED |
| Vòng giữ PID 1 | `init:470-473` (`while true; sleep 3600`) | Không cho PID 1 thoát | `nova-init` reap/signal loop | NOT_STARTED |

### 3.2 Recovery PID 1

`rootfs-overlay-recovery/init` (86 dòng, `#!/bin/sh`): mount API fs, USB
gadget RNDIS/ACM, `udhcpd`, getty, Dropbear, `recovery-ui`, in menu lên
console, giữ PID 1 bằng `sleep 3600`.

Các script recovery: `flash-image`, `flash-novalinux`, `list-parts`,
`restore-lineage` (`rootfs-overlay-recovery/usr/bin/*`) dùng `head`, `sed`,
`grep`, `dd`, `sha256sum`, `curl`, `reboot`.
Thay thế: `nova-recovery` (Milestone 7) + `nova-storage`; **giữ nguyên UI và
lệnh hiện tại** cho tới khi có test đầy đủ. Trạng thái: NOT_STARTED.

## 4. BusyBox và các applet đang dùng

Nguồn: minirootfs (`/bin/busybox`, `/bin/busybox-extras`) và các script
overlay. Danh sách applet quan sát được (không đầy đủ tuyệt đối):

`sh, ash, mount, umount, mkdir, ln, rm, cp, mv, cat, echo, printf, ls, grep,
sed, head, tail, tr, wc, cut, sort, uniq, sleep, kill, wait, date, hostname,
ip, ifconfig, netstat, getty, ntpd, wget, timeout, basename, dirname, chmod,
chown, touch, dd, reboot, sha256sum, tar, gzip, udhcpc, udhcpd`.

Phân loại:

| Nhóm | Applet | Thay thế Rust | Trạng thái |
|---|---|---|---|
| Syscall/Linux API đơn giản | `mount`, `umount`, `mkdir`, `ln`, `rm`, `cp`, `mv`, `cat`, `chmod`, `chown`, `touch`, `dd`, `reboot`, `hostname`, `sleep`, `kill`, `date` | `nova-mount`, `nova-reboot`, `nova-power`, `nova-device`, `nova-sysinfo` | NOT_STARTED |
| Xử lý văn bản trong script | `sed`, `grep`, `awk`, `head`, `tail`, `tr`, `cut`, `sort`, `uniq`, `wc` | Chưa thay ngay; chỉ cần khi port script sang Rust thì không còn dùng | LEGACY_DEPENDENCY |
| Mạng | `ip`, `ifconfig`, `netstat`, `udhcpc`, `udhcpd`, `wget`, `ntpd` | `nova-network`, `nova-net`, `nova-log` | NOT_STARTED |
| Console | `getty` | Giữ BusyBox hoặc `nova-getty` | LEGACY_DEPENDENCY |
| Shell | `sh`/`ash` | Giữ cho tới khi mọi script đã port; sau đó có thể thay bằng service configs | LEGACY_DEPENDENCY |

**Không** loại bỏ BusyBox khỏi ảnh cho tới khi tất cả script cần shell đã
được port và có test; BusyBox chỉ bị loại khi build `nova-native` không còn
file nào `#!/bin/sh`.

## 5. Các thành phần cụ thể

### 5.1 Network

| Thành phần | Bằng chứng | Hợp đồng | Rust | Trạng thái |
|---|---|---|---|---|
| `wifi-up.sh` | `rootfs-overlay/usr/bin/wifi-up.sh:1-139` | QRTR, modem PIL, WLFW BDF/cal, qcacld, `wpa_supplicant`, `udhcpc`, `ip`, time/weather sync | `nova-network` (Wi-Fi/DHCP/IP/DNS), `nova-service` cho wpa_supplicant | NOT_STARTED |
| `wifi-join` | `rootfs-overlay/usr/bin/wifi-join` | Thêm mạng Wi-Fi vào `wpa_supplicant.conf`, DHCP | `nova-network` | NOT_STARTED |
| `usb-mode` | `rootfs-overlay/usr/bin/usb-mode` | Gadget RNDIS/ACM/MTP/PTP, DHCP, console | `nova-network` (`usb-mode`) + `nova-device` (FunctionFS) + `nova-mtp` (Rust) | MIGRATED (host test) |
| QRTR/rmtfs/tqftpserv/pd-mapper | `make_rootfs.sh:446-448` (`out/` binaries) | Dịch vụ QRTR cho modem/Wi-Fi | Giữ binary hiện tại; nguồn gốc cần ghi rõ (hiện không có source trong repo, xem `docs/wifi.md:743`) | LEGACY_DEPENDENCY |
| `wpa_supplicant`, `iw` | `make_rootfs.sh:450-453` | nl80211, scan, join | Giữ `LEGACY_DEPENDENCY`; có thể dùng nl80211 Rust sau | LEGACY_DEPENDENCY |
| `dropbear` | `init:194-200` | SSH | `LEGACY_DEPENDENCY`; SSH Rust là hạng mục sau | LEGACY_DEPENDENCY |

### 5.2 Storage / device

| Thành phần | Bằng chứng | Hợp đồng | Rust | Trạng thái |
|---|---|---|---|---|
| GPT helper `gptnames` | `make_rootfs.sh:176`, `init:203,261,300`; source `tools/...` | Đọc GPT, in `name index start size` | `nova-device`/`nova-storage` | NOT_STARTED |
| mount ext4 userdata | `init:206` | `/opt` rw, giữ dữ liệu người dùng | `nova-storage` (ioctl/syscall, fsck-safe) | NOT_STARTED |
| mount exfat/vfat SD | `init:234-255` | Tự mount thẻ | `nova-storage` | NOT_STARTED |
| Mount firmware vfat | `init:257-309` | ro firmware partition | `nova-mount` | NOT_STARTED |
| `/dev` management | `init:7-9` devtmpfs/devpts | devtmpfs + pts | `nova-device` (netlink uevent) | NOT_STARTED |

### 5.3 Package / app install

- `qeaf-install` (`rootfs-overlay/usr/bin/qeaf-install`, 9,5 KB) và
  `qeaf-preload` (4,2 KB) là script shell dùng `zip`, `sha256sum`, `cp`,
  `sed`, `qeaf-run`, `qeaf-verify` để cài `.qeapp`. Đây là cài **ứng dụng
  QEAF**, không phải APK; giữ nguyên hành vi.
- `nova-pkg` (Milestone 6) sẽ quản lý gói hệ thống `.nvpkg`, không thay cơ
  chế `.qeapp` hiện có. Trạng thái: NOT_STARTED.
- `zip-3.0-r13.apk` từ Alpine được dùng cho installer; có thể thay bằng thư
  viện Rust zip hoặc giữ `LEGACY_DEPENDENCY`.

### 5.4 Recovery

Như §3.2. Ngoài ra `make_recovery.sh:48` dùng `openssl passwd -6` (OpenSSL
trên máy build) để tạo hash mật khẩu root; `make_recovery.sh:87` dùng `cpio`
và `gzip` của máy build. Đây là công cụ build-time, không nằm trong rootfs;
có thể thay bằng Rust (`cpio` + nén) trong `nova-recovery`/build tool.

### 5.5 Thành phần Rust đã có (TESTED, vẫn chạy trên base Alpine)

| Thành phần | Nguồn | Vai trò | Ghi chú |
|---|---|---|---|
| `nova-drives` | `tools/drives-rs` | HAL census, firmware parse, storage, telephony, sensors/rotation | Static aarch64 musl (rust-lld); đã cài `/usr/bin/nova-drives` |
| `nova-music-player`, `nova-video`, `nova-livewall` | `tools/media-rs` | Player/video/live wallpaper | FFmpeg dlopen từ `/opt/ffmpeg/lib`; musl |
| `nova-ui-rs` | `tools/media-rs/crates/nova-ui-rs` | UI helpers cho app Rust | Thư viện |
| `firefox-rs` | `tools/firefox-rs` | Browser UI/Gecko bridge | Build (`libfirefox_ui.a`) |

Các thành phần này chứng minh Rust chạy được trên kernel 4.14, nhưng **không
làm giảm phụ thuộc Alpine** cho tới khi rootfs base được thay.

### 5.6 Khôi phục driver/firmware + USB/Bluetooth/Wi-Fi/audio bằng Rust (2026-12-20)

Các thành phần bị mất khi bỏ Alpine đã được đưa lại và viết lại bằng Rust
trong ảnh native (không còn C helper legacy cho MTP/BT/Wi-Fi CLI/audio route):

| Hạng mục | Bằng chứng / hợp đồng legacy | Bản native | Kiểm thử |
|---|---|---|---|
| USB enumeration + MTP/PTP | `tools/mtp/mtp-responder.c`, `usb-mode mtp/ptp`, VID/PID `0x18d1:0x4ee1/0x4ee2`, cây `/opt/storage` | `/usr/bin/usb-mode` (Rust) + `/usr/bin/nova-mtp` (Rust): FunctionFS descriptors MTP 6/1/1, MTP/PTP ops, folder creation, SendObject response-before-data | `MTP_BIN=…/nova-mtp python3 tools/mtp/test_mtp.py` PASS; `cargo test` 129 test pass |
| USB mode khi boot | `init` gọi `usb-mode boot` sau `/opt` | `nova-init` dùng `usb::boot_mode()` (file `/opt/state/usb_mode` thắng config); sửa lỗi unbind UDC ghi rỗng → `"\n"` | cargo test + boot rehearsal |
| Bluetooth HCI + control | `btattach`, BlueZ `bluetoothctl` | `/usr/bin/nova-btattach` (Rust termios/HCI line discipline/QCA proto) + `[service.btattach]`; `/usr/bin/bluetoothctl` (Rust MGMT + L2CAP, cache `/opt/state/bluetooth_devices`); `nova-bt` MGMT CLI; firmware qca links + rfkill | cargo test/build; cross build 343.336 B `nova-btattach`, 376.328 B `bluetoothctl` |
| Wi-Fi bring-up + control | `qrtr-ns`, `wlfwprobe`, `wpa_cli`, `wifi-join`, `wpa_supplicant` | `/usr/bin/nova-qrtr-ns` (Rust), `/usr/bin/nova-wlfwprobe` + `nova_network::qrtr::wlfw_download_bdf` (Rust), `/usr/bin/wpa_cli` (Rust control-socket CLI), `nova-wifid`/`wifi-join`/DHCP/netd Rust; `wpa_supplicant` 2.11 upstream build musl/zig; `rmtfs`/`tqftpserv`/`pd-mapper` binary upstream | cargo test QRTR/QMI/TLV + cross build; full initramfs manifest |
| Loa / mic | `audio-route`, `nova-audio-route`, `tinymix` | `/usr/bin/audio-route` + `/usr/bin/nova-audio-route` (Rust ALSA-uAPI mixer, enum-name resolve, WCD937x headphone, TAS2563 speaker, AMIC1 mic); `[service.audio-route]`; `nova-aplay` PCM/WAV/tone/mixer; exact 4.14 ALSA uAPI checked by C probe | cargo test and aarch64 build pass; route on violet still required |
| Firmware modem/BT/qca | `init:257-309`, `wifi-up.sh` | Nova Native packages only overlay `tas2563_uCDSP.bin`; `hardware.rs` mounts modem + bluetooth partitions read-only and creates aliases, including `/lib/firmware/image` → `/modem/image` and `modem_pr`; no firmware copied from legacy rootfs | manifest records overlay SHA; device card/WLFW verification required because legacy stock ADSP/WLAN override is not packaged |
| Loa / mic CLI | `alsa-utils` (`aplay`, `arecord`), `volume-set` | `aplay` (Rust PCM/WAV/raw + scale S16 theo `/opt/state/volume_state` cho `default`/`ring`/`alarm`), `arecord` (Rust capture WAV/raw), `volume-set` (Rust CLI + state files + PA headroom/call gain) | cargo test; cross build 371.768 B / 371.288 B / 346.472 B; chờ test card thật |
| Thẻ nhớ ngoài | `init` watcher exFAT/VFAT | `nova-sdcard` Rust + service `[service.sdcard]` | cross build; boot rehearsal |
| Resume/deep-sleep USB | shell gọi `sh /usr/bin/usb-mode boot` | `/usr/bin/usb-mode` là wrapper POSIX `exec /usr/bin/usb-mode.bin "$@"` (binary Rust đặt cạnh); shell `dash` gọi được sau resume và bind lại UDC | build manifest kiểm tra wrapper + binary aarch64; log thực tế xác nhận lỗi ELF + dash làm USB mất sau ~30 s |

Ghi chú: `wpa_supplicant` (upstream 2.11, BSD, build musl bằng zig, không lấy
từ Alpine), `rmtfs`, `tqftpserv`, `pd-mapper` vẫn là daemon upstream C; các
phần còn lại của Wi-Fi/Bluetooth/audio/USB/MTP là Rust. Ảnh native cũng tạo
`/readwrite` cho `tqftpserv`, bật loopback `lo` + `127.0.0.1/8` trong
`nova-netd`, retry `/dev/wlan ON` và chờ `/dev/subsys_modem` tối đa 30 s
trong `nova-wifid`, giống các bước legacy còn thiếu. Kernel 4.14, DTB,
firmware Qualcomm và QEAF ABI v2–v10 không đổi. Các mục kernel-limited vẫn
báo đúng theo HAL `nova-drives hal`: camera nội bộ (ISP), sensors, GPS, FM,
IR, fingerprint TEE, modem/telephony userspace (QMI) giữ
DEGRADED/FAILED/DEFERRED.

## 6. Kernel và các thành phần không được thay đổi

Không port lại: kernel 4.14.357, DTB violet, firmware Qualcomm, DRM/KMS,
evdev/touchscreen, USB RNDIS/ACM, QEAF Runtime/ABI, Nova Shell, Nova UI
Toolkit, các app hệ thống. Chúng chỉ được **giữ tương thích** và kiểm thử
trong các giai đoạn sau.

## 7. Đánh giá runtime và libc

- **musl**: hiện lấy từ Alpine APK (loader `/lib/ld-musl-aarch64.so.1`).
  Hướng đúng: dự án tự quản lý musl upstream (version + config + build) hoặc
  dùng musl đi kèm Rust target `aarch64-unknown-linux-musl` (self-contained).
  Không tự viết libc.
- **Rust std**: hỗ trợ `aarch64-unknown-linux-musl`; static linking mặc định
  với target musl. Cần kiểm tra kích thước, RAM, startup time trên máy.
- **Kernel 4.14**: tránh syscall/API mới hơn (ví dụ `clone3`, `io_uring`,
  `openat2`, `pidfd`, `landlock`, `memfd_secret`). Rust std có thể dùng
  `statx`/`getrandom` tùy version → phải chạy test trên máy thật.
- **Dynamic linker / ELF loader**: kernel 4.14 nạp ELF64 aarch64 bình
  thường; binary musl static không cần loader. Với binary động, giữ
  interpreter `/lib/ld-musl-aarch64.so.1` và không phụ thuộc glibc.
- **Thư viện native hiện tại**: FFmpeg (`/opt/ffmpeg/lib`), ALSA, BlueZ,
  Dropbear, wpa_supplicant - giữ nguyên như `LEGACY_DEPENDENCY` có khai báo.
- **Không** dùng crate mặc định là tương thích 4.14; mỗi crate phải được
  đánh giá syscall tối thiểu.

## 8. Rủi ro tương thích chính

1. **Boot chain**: initramfs Alpine hiện là PID 1; thay init sai là không boot.
   Giảm thiểu: initramfs thử nghiệm riêng, giữ ảnh cũ, chỉ flash khi có xác
   nhận.
2. **Shell script phụ thuộc BusyBox**: applet/flag khác nhau giữa BusyBox và
   coreutils. Giảm thiểu: audit từng script, test trên host.
3. **Daemon ngoài (BlueZ/Dropbear/BlueALSA/wpa_supplicant)**: nếu bỏ Alpine
   phải tự đóng gói + cung cấp thư viện; giảm thiểu bằng `LEGACY_DEPENDENCY`
   có manifest riêng.
4. **musl loader/ABI**: binary C hiện link Alpine musl; đổi loader có thể vỡ.
   Giảm thiểu: static hóa từng bước và test ELF.
5. **Kernel 4.14**: crate mới có thể gọi syscall không tồn tại; giảm thiểu
   bằng test trên máy thật/giả lập và giới hạn dependency.
6. **Recovery**: thay script flash có thể mất khả năng cứu máy; giữ nguyên
   recovery hiện tại tới khi có test offline đầy đủ.
7. **Dữ liệu người dùng**: `/opt` userdata ext4; mọi thao tác storage phải
   read-only hoặc qua test image, không format.

## 9. Thứ tự đề xuất (chưa thực hiện)

1. Phase B: dựng `native/` + build cross `aarch64-unknown-linux-musl`, chạy
   thử trên host, chưa thay init.
2. Phase C: `nova-init` chạy trong initramfs thử nghiệm, PID 1 thật, có
   rollback.
3. Phase D: `nova-service`, `nova-mount`, `nova-device`, `nova-network`,
   `nova-storage` - chuyển từng service, so sánh log/hành vi.
4. Phase E: `nova-pkg` + `nova-recovery`.
5. Phase F: initramfs `nova-native` không Alpine; boot thử.
6. Phase G: test, tích hợp, rollback.

Mỗi bước phải dừng và báo cáo trước khi làm thay đổi lớn.

## 10. Bảng trạng thái tổng hợp

| # | Hạng mục | Trạng thái |
|---|---|---|
| 1 | Alpine minirootfs base | MIGRATED trên nhánh native (initramfs Rust không minirootfs); legacy vẫn là mặc định rollback |
| 2 | Alpine repository / apk-tools | MIGRATED trên nhánh native (`build_native_*` không dùng apk/repo) |
| 3 | PID 1 `nova-init` | MIGRATED - boot thật trên Redmi Note 7 Pro 2026-12-20 |
| 4 | `nova-service` manager | MIGRATED - `nova-serviced` + CLI, smoke test pass |
| 5 | `nova-mount` / `nova-device` | TESTED - GPT userdata mount thật, uevent netlink, USB modes; MTP/PTP FunctionFS + `usb-mode` đã port (18:03 2026-12-20, host test) |
| 6 | `nova-network` | IN_PROGRESS - DHCP Rust + rtnetlink; Wi-Fi vẫn cần wpa_supplicant |
| 7 | `nova-storage` | TESTED - statvfs/mount/IO stats/sync; fsck còn thiếu |
| 8 | `nova-pkg` + `nova-app` | TESTED trên host - chưa nối vào boot |
| 9 | `nova-recovery` | IN_PROGRESS - backup/restore/verify Rust; UI recovery Alpine hiện tại vẫn giữ |
| 10 | BusyBox thay thế | MIGRATED trên nhánh native (không BusyBox trong ảnh); legacy giữ |
| 11 | musl tự quản lý | IN_PROGRESS - Rust static dùng musl self-contained; binary C legacy static (glibc) là bước chuyển tiếp |
| 12 | Dropbear / BlueZ / BlueALSA / ALSA / eSpeak / wpa_supplicant | Dropbear: MIGRATED (upstream 2026.95 build musl/zig); còn lại LEGACY_DEPENDENCY |
| 13 | Rust components hiện có (`nova-drives`, `media-rs`, `nova-ui-rs`, `firefox-rs`) | TESTED |

## 11. Rollback

- `main` và ảnh boot đang chạy không bị đổi.
- Mọi thay đổi nằm trên `feature/rust-native-userspace`; rollback = `git
  checkout main`.
- Backup trước release: `C:\Users\doxuanhop\backups\LinuxViolet-pre-v0.3.0-20261219-193427`
  (bản sao đầy đủ 10,08 GB, 14.039 file).
- Recovery hiện tại (`out/recovery-novalinux.img` bản đã biết) vẫn là đường
  cứu máy; không sửa trong giai đoạn A.
