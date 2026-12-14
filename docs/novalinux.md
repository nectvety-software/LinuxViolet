# NovaLinux — tổng quan hệ thống

NovaLinux là một bản Linux tối giản chạy trên Redmi Note 7 Pro ("violet",
SoC SM6150 / Snapdragon 675). Hệ thống gồm một kernel Linux 4.14 của LineageOS
cộng với initramfs Alpine 3.25; mọi thành phần userspace (UI, store, runtime
ứng dụng) đều nằm trong initramfs và overlay riêng, không cần Android
userspace, không LVGL, không X/Wayland.

## 1. Phần cứng và màn hình

- SoC SM6150, kernel `4.14.357-openela-perf` build từ
  `/root/lineageos-src/kernel/xiaomi/sm6150` với fragment `kernel/novalinux.config`.
- Màn hình 1080×2340, panel AMOLED; backlight qua
  `/sys/class/backlight/panel0-backlight/brightness`.
- Cảm ứng NVT qua evdev (`/dev/input/event1`), phím cứng gpio-keys
  (`event2`: POWER 116, VOLUMEUP 115, VOLUMEDOWN 114), qpnp-pon `event0`.
- Đồ hoạ: launcher và QEAF runtime đi thẳng DRM/KMS trên `/dev/dri/card0`
  (connector 28, CRTC 108 được dò tại runtime), dumb buffer + page flip.

## 2. Chuỗi boot

Ảnh boot dùng **Android boot header v2** (`tools/mkbootimg.py`), đóng gói:

1. `Image.gz` — kernel (`/root/build/violet-kernel/arch/arm64/boot/Image.gz`).
2. `initramfs.cpio.lzma` — Alpine minirootfs + overlay NovaLinux (nén LZMA;
   gzip vượt giới hạn ramdisk của bootloader trên violet).
3. `dtb.img` — device tree lấy từ OTA violet.

Cmdline (giữ nguyên trong `build/build_boot.sh` và `build/make_recovery.sh`):

```
console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000
androidboot.hardware=qcom androidboot.console=ttyMSM0
service_locator.enable=1 lpm_levels.sleep_disabled=1
loop.max_part=7 androidboot.fstab_suffix=emmc console=ttyGS0
```

Hai ảnh được sinh ra:

| Ảnh | Nguồn | Ghi vào phân vùng |
|---|---|---|
| `boot-novalinux.img` | `build/make_rootfs.sh` + `build/build_boot.sh` | `boot` (violet: `p76`) |
| `recovery-novalinux.img` | `build/make_recovery.sh` | `recovery` (violet: `p77`) |

Số phân vùng được tra bằng tên qua `gptnames` (không hard-code p76/p77 trong
init); `userdata` là phân vùng ext4 chứa store, `modem` là FAT chứa firmware.

## 3. Initramfs hệ thống thường

Nội dung: Alpine 3.25 minirootfs (aarch64) + `dropbear`, `zlib`,
`utmps-libs`, `skalibs-libs`, `busybox-extras`, overlay `rootfs-overlay/`.
Mật khẩu root mặc định `novalinux` (hash SHA-512 sinh bằng `openssl passwd -6`
trong lúc build).

`rootfs-overlay/init` (PID 1) thực hiện:

1. Mount `proc`, `sysfs`, `devtmpfs`, `devpts`, tmpfs cho `/tmp` và `/run`.
2. Hostname `violet-linux`, `/etc/resolv.conf` → `1.1.1.1`.
3. USB gadget `g1` qua configfs: **RNDIS** (`rndis.usb0`) + **ACM**
   (`acm.usb0`), VID:PID `1d6b:0104`. Đây là chế độ **tether** mặc định; sau
   khi mount `userdata`, `usb-mode boot` áp lại lựa chọn đã lưu ở
   `/opt/state/usb_mode` (charge / MTP / tether). Xem [usb.md](usb.md).
4. Chờ 3 s, dò interface `usb*`/`rndis*`, đặt `192.168.42.1/24`,
   chạy `udhcpd` để cấp IP cho PC (thường là `192.168.42.2`).
5. `getty` trên `/dev/ttyGS0` (serial console qua cổng COM của Windows).
6. Dropbear SSH cổng 22, tự khởi động lại mỗi 20 s nếu bind thất bại.
   Đăng nhập: `ssh root@192.168.42.1`, mật khẩu `novalinux`.
7. Mount phân vùng `userdata` (ext4) vào `/opt`, tạo `/opt/apps`; tạo
   `/mnt/sdcard` và chạy watcher mount thẻ microSD ngoài (`mmcblk1`, exFAT
   hoặc VFAT) mỗi 10 s, nên cắm/rút thẻ giữa chừng vẫn dùng được.
8. Mount `modem` (vfat, ro) vào `/modem`, symlink `modem.*` vào
   `/lib/firmware/`.
9. Chạy `wifi-up.sh` ở nền (log `/tmp/wifi-up.log`): symlink phân vùng QRTR
   (`modemst1/2`, `fsc`, `fsg`), symlink firmware modem, tắt restart tự động
   của subsystem, chạy `qrtr-ns`/`rmtfs`/`tqftpserv`/`pd-mapper`, PIL-boot
   modem, tải BDF/cal qua WLFW (`wlfwprobe`), `echo ON > /dev/wlan`,
   `ip link set wlan0 up`, rồi `wpa_supplicant` với
   `/opt/wifi/wpa_supplicant.conf` (fallback `/etc/wpa_supplicant.conf`).
   Nếu đã có mạng lưu sẵn, script chờ `wpa_state=COMPLETED` và chạy `udhcpc`.
10. Tắt runtime-suspend cho các I2C controller để cảm ứng không bị treo.
11. Bật backlight mức 3200 rồi chạy vòng lặp tự khởi động lại
    `/usr/bin/nova-launcher` (log `/tmp/launcher.log`).

## 4. Store và cài ứng dụng

- PC chạy HTTP server tĩnh cổng **8000** phục vụ thư mục `out/`
  (boot image, recovery image, `out/apps`).
- `tools/make-repo.sh` đóng gói app demo thành `out/apps/demo.tar.gz` và ghi
  `out/apps/index.txt`, mỗi dòng: `id|name|file|sha256|size`.
- Launcher tải `<store>/index.txt` (mặc định
  `http://192.168.42.2:8000/apps`, đổi được qua `STORE_BASE` trong
  `/etc/nova-ui.conf`), tải gói về `/tmp/app.pkg`, kiểm tra
  `sha256sum -c`, rồi:
  - `*.tgz` → `tar -xzf` vào `/opt/apps/<id>`;
  - còn lại → giao cho `/usr/bin/qeaf-install` (`.qeapp` / `.vqea`).
- Mỗi app trong `/opt/apps/<id>` có `app.conf` (`NAME=`, `EXEC=`, `ICON=`)
  và script chạy; launcher quét thư mục này để dựng lưới ứng dụng.

Chi tiết định dạng gói và runtime: xem [qeaf.md](qeaf.md).

## 5. Recovery

`rootfs-overlay-recovery/` là một initramfs riêng (hostname
`violet-recovery`) dùng cùng cơ chế RNDIS + ACM + SSH, nhưng chạy
`/usr/bin/recovery-ui` thay cho launcher. UI ưu tiên `/dev/fb0`, nếu không có
thì dùng DRM/KMS.

Công cụ trong recovery:

| Lệnh | Chức năng |
|---|---|
| `list-parts` | In bảng GPT (tên + số phân vùng) |
| `flash-image <part> <url\|file> [sha256] [-y]` | Ghi ảnh vào phân vùng, đọc lại xác minh |
| `flash-novalinux [sha256] [-y]` | Tải `boot-novalinux.img` từ PC và ghi vào `boot` |
| `restore-lineage [-y]` | Khôi phục boot LineageOS từ ảnh đã sao lưu |

`/etc/recovery.conf` chứa URL và SHA-256 của các ảnh
(`NOVA_BOOT_URL/SHA`, `LIN_BOOT_URL/SHA`, `NOVA_REC_URL`, `LIN_REC_URL/SHA`).
Hash của boot NovaLinux được nhúng lúc build recovery, nên **phải build lại
recovery sau khi đổi boot image** nếu muốn UI hiển thị hash mới.

Quy trình flash chuẩn (chỉ khi người dùng đồng ý):

1. Boot vào recovery (ghi `recovery-novalinux.img` vào phân vùng `recovery`
   bằng công cụ hiện có, hoặc dùng đường khôi phục đã dựng sẵn trên máy).
2. Kiểm tra kết nối: `ssh root@192.168.42.1` hoặc console COM.
3. `flash-novalinux <sha256> -y` (hoặc
   `flash-image boot http://192.168.42.2:8000/boot-novalinux.img <sha256> -y`).
4. Xác nhận dòng `VERIFIED` + hash đọc lại khớp.
5. `reboot` để vào hệ thống thường.

## 6. Build

Toàn bộ build chạy trong WSL (Ubuntu) với toolchain
`aarch64-linux-gnu-gcc-12`; thư mục làm việc `/root/build`.

```sh
# kernel (chỉ khi đổi config/driver)
bash build/build_kernel.sh

# initramfs hệ thống thường -> /root/build/initramfs.cpio.lzma
bash build/make_rootfs.sh

# boot image -> /root/build/out/boot-novalinux.img
bash build/build_boot.sh

# recovery image -> /root/build/out/recovery-novalinux.img
bash build/make_recovery.sh
```

`make_rootfs.sh` build luôn launcher (`nova-launcher`), runtime
`qeaf-run` (qua `tools/qeaf/build.sh`) và cài `qeaf-install`; nếu một trong
các mục tiêu thiếu hoặc không chạy được, script dừng với `missing: ...`.
Lưu ý script dùng `set -euo pipefail`: khi gọi tự động phải kiểm tra mã trả
về của chính script, không qua pipeline `| tail` (exit code của `tail` che
mất lỗi).

## 7. Kiểm thử trên máy không cần flash

Có thể chạy bản launcher mới ngay trong recovery:

```sh
# upload (PC, Git Bash) — phải tắt chuyển đổi đường dẫn MSYS
export MSYS2_ARG_CONV_EXCL='*'
python tools/ssh-exec.py run "pkill -x nova-launcher; rm -f /tmp/nova-launcher"
python tools/ssh-exec.py put out/nova-launcher-ios /tmp/nova-launcher
python tools/ssh-exec.py run "chmod +x /tmp/nova-launcher; \\
  setsid /tmp/nova-launcher >/tmp/launcher.log 2>&1 < /dev/null & sleep 2; \\
  pgrep -x nova-launcher; cat /tmp/launcher.log"
```

- Phải `pkill` trước khi ghi đè vì binary đang chạy (text busy).
- Trong recovery, `recovery-ui` giữ DRM master — cần `pkill recovery-ui`
  trước khi chạy launcher; ngược lại launcher sẽ báo lỗi init display.
- Log chuẩn khi thành công: `drm: conn=... crtc=... mode=1080x2340...` và
  `flip: ok`.

## 8. Hạn chế đã biết

- **Wi-Fi**: đã hoạt động qua icnss/qcacld + WLFW (BDF/cal) và
  `wpa_supplicant`. UI có màn hình chọn mạng (Control Center `W` hoặc
  Settings → Wi-Fi); credential lưu ở `/opt/wifi/wpa_supplicant.conf` khi
  userdata mount được và được nối lại lúc boot. Chưa hỗ trợ WEP, hotspot và
  SSID ẩn. Driver/firmware vẫn có thể gặp lỗi modem; restart tự động của
  subsystem đã bị tắt để tránh reboot cả máy. Chi tiết chuỗi bring-up,
  WLFW/BDF và userland: [wifi.md](wifi.md).
- **Bluetooth** (đang bring-up, chưa hoạt động):
  - Kernel: BT core/BREDR/LE có sẵn; `BT_HCIUART` + `SERDEV` + `QCA`,
    `BT_HIDP`, `UHID`, `SERIAL_DEV_BUS` đã bật trong `novalinux.config`.
  - Firmware: phân vùng riêng `bluetooth` (p38, FAT16) chứa `crbtfw21.tlv`,
    `crnv21.bin`...; `init` mount ro tại `/btfw` và symlink vào
    `/lib/firmware/qca/`.
  - `tools/bt/btattach.c` gắn HCI line-discipline (proto QCA) vào
    `/dev/ttyHS0`; có chế độ `probe` gửi HCI_Reset thô để kiểm tra chip.
  - **Chip sống**: probe thô thấy HCI_Reset trả lời ở 115200
    (`04 0e 04 01 03 0c 00`) và cả lệnh QCA version `0xfc00` cũng trả lời
    (`04 ff 05 …` + command complete). Tốc độ UART của chip giữ trạng thái
    qua reboot (không có reset GPIO) nên có lúc gặp 3 Mbaud.
  - `btattach` tự dò tốc độ (115200 → 3M) trước khi gắn ldisc; kernel patch
    `init_speed = 0` để driver không ép lại (xem
    `kernel/qca-bt-init-speed.patch`).
  - `hci0` xuất hiện nhưng `qca_setup` vẫn hỏng: `Frame reassembly failed`
    rồi `0xfc00 tx timeout` (~10 s) - chuỗi chuyển baud + tải firmware của
    driver 4.14 không phù hợp WCN3990.
  - Chặn hiện tại: `btqca/hci_qca` 4.14 không có đường tải firmware WCN3990
    (chỉ ROME/HST/GNA); chưa có BlueZ userspace trong initramfs.
  - Bước tiếp: port WCN3990 (reset GPIO, baud handling, TLV download) từ
    mainline; sau đó thêm BlueZ (dbus) cho ghép đôi/HID; A2DP/HFP còn cần
    audio stack và telephony.
- **Font**: bảng 8×16 sinh từ **Roboto** (OFL, wght 400/wdth 75) qua
  `tools/ui-kit/gen_font_roboto.py`, chỉ có ASCII; **tiếng Việt có dấu được vẽ thật** bằng
  glyph gốc + ô dấu trong `tools/ui-kit/nova-ui.c` (bảng `vn_lo`/`vn_up`,
  xem `docs/ui.md` mục 13). UTF-8 còn lại được giải mã theo codepoint và
  chuyển thành ASCII không dấu qua bảng `tools/ui-kit/nova-xlit.h` (sinh bởi
  `gen_xlit.py`), ví dụ "München" → "Munchen"; ký tự không ánh xạ được in `?`.
  Áp dụng cho launcher và nova-browser (font 8×8 của QEAF runtime vẫn riêng).
- **UI store** cần PC chạy HTTP server cổng 8000; không có mạng Internet
  trực tiếp trên máy.

## 9. Bản đồ thư mục

```
LinuxViolet/
├── build/                 # build_kernel, make_rootfs, build_boot, make_recovery
├── kernel/novalinux.config
├── rootfs-overlay/        # init (PID1), etc/, usr/bin/qeaf-install
├── rootfs-overlay-recovery# init recovery, flash-image, flash-novalinux, ...
├── tools/
│   ├── launcher/          # launcher.c (UI, store, gestures)
│   ├── ui-kit/            # nova-ui.c/h (DRM/KMS, evdev, gestures, text)
│   ├── qeaf/              # qeaf-run, qen_loader, packaging tools
│   ├── recovery-ui/       # recovery UI
│   ├── mkbootimg.py       # boot header v2 assembler
│   ├── ssh-exec.py        # paramiko runner (run/put/get)
│   └── make-repo.sh       # dựng out/apps
└── out/                   # boot/recovery images + apps repo
```

## 10. Đồng bộ giờ

- Khi khởi động, `/init` khôi phục giờ từ `/opt/state/time` (định dạng
  `YYYY-MM-DD HH:MM:SS` UTC) nếu "Tự động" (`/opt/state/time_auto`) đang bật;
  shell lưu lại mỗi phút trong lúc chạy.
- Khi Wi-Fi có địa chỉ (`wifi-up.sh` sau DHCP, hoặc `wifi-join` khi kết nối từ
  giao diện), `/usr/bin/time-sync` chạy `busybox ntpd -q` với
  pool.ntp.org / time.google.com / time.cloudflare.com rồi ghi lại
  `/opt/state/time`.
- Múi giờ: `/opt/state/tz` (chuỗi POSIX, mặc định `ICT-7`); Cài đặt → Ngày &
  giờ có danh sách 12 múi giờ, định dạng 12/24 giờ (`/opt/state/time24`),
  đồng hồ kép UTC ở màn hình khóa (`/opt/state/dual_clock`) và chỉnh tay
  khi tắt tự động.
