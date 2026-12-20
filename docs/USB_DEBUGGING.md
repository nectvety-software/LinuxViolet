# USB debugging và các chế độ cắm cáp (Nova Native)

Mục tiêu: giữ trải nghiệm USB của bản cũ (tether RNDIS + ACM + SSH) trên
userspace Rust **không dùng Alpine**.

## 1. Các chế độ USB

Lưu ở `/opt/state/usb_mode`, đổi bằng console native:

```
usbmode            # in chế độ hiện tại + có cáp hay không
usbmode charge     # không bật function, PC chỉ thấy bộ sạc
usbmode tether     # RNDIS + ACM (mặc định)
usbmode debug      # như tether nhưng cần /opt/state/usb_debug_trusted
```

- `debug` khi chưa tin cậy: lúc boot tự hạ về `charge`; khi đổi tay trả lỗi
  (giống quy tắc của `usb-mode` cũ).
- Gadget configfs: `/sys/kernel/config/usb_gadget/g1`, function
  `rndis.usb0` + `acm.usb0`, bind UDC `a600000.dwc3`.
- Code: `native/crates/nova-device/src/usb.rs`; init gọi
  `[init] usb_mode` (mặc định `tether`).
- MTP/PTP (FunctionFS + responder) chưa port - ghi nhận là hạng mục sau.

## 2. Mạng USB

`nova-netd` (`native/crates/nova-network/src/bin/nova-netd.rs`):

- đặt interface USB (usb0/rndis0) lên, gán `192.168.42.1/24`;
- chạy DHCP server Rust (`nova-network::dhcp`) cấp cho PC địa chỉ
  192.168.42.10–249 (cố định theo MAC), router/DNS = 192.168.42.1;
- ghi `/etc/resolv.conf`.

Không dùng `udhcpd`/`dnsmasq`/BusyBox.

## 3. SSH

- **Dropbear 2026.95**, build từ source upstream bằng
  `build/build_dropbear.sh` (MIT license, tarball ghim sha256
  `cf7de5b2…`), cross-compile static `aarch64-linux-musl` bằng zig cc.
  Đây là daemon ngoài được **đóng gói độc lập**, không phải gói Alpine
  (`alpine_packages=none` trong manifest).
- Service: `dropbear -R -p 22 -E -F` sau `netd`. `-R` tự sinh host key vào
  `/etc/dropbear` (ramfs) ở mỗi lần boot.
- Tài khoản: `root` / mật khẩu mặc định `novalinux` (hash `$6$` sinh lúc
  build bằng `openssl passwd -6`, lưu `/etc/shadow`). Đây là ảnh phát triển:
  đổi mật khẩu trước khi dùng thật.
- Shell của root là `/usr/bin/nova-console` (chế độ stdio): qua SSH bạn nhận
  cùng console quản trị:

```
help | status | ps | log [n] | mounts | ls [path] | cat <path> [max]
usbmode [charge|tether|debug] | recovery | fastboot | poweroff | reboot | exit
```

- `recovery`: ghi BCB `boot-recovery` vào misc (backup 2 KB vào
  `/opt/state/misc-bcb-backup.bin`) rồi reboot vào recovery.
- `fastboot`: reboot với lý do `bootloader` (best-effort).

## 4. Kết nối từ PC

1. Cắm cáp USB vào PC (chế độ mặc định `tether`).
2. PC nhận DHCP lease `192.168.42.x`; ACM hiện COM port (console native).
3. SSH:

```sh
ssh root@192.168.42.1        # mật khẩu: novalinux
```

Chỉ mở trên link USB cục bộ, không có Wi-Fi trong initramfs này.

## 5. Bảo mật

- `usb_debug_trusted` là cổng cho chế độ debug; `tether` (boot mặc định)
  cũng mở SSH với mật khẩu mặc định - chỉ dùng trong ảnh phát triển.
- Không có xác thực khoá công khai trong ảnh; có thể thêm `authorized_keys`
  vào `/etc/dropbear` hoặc `/root/.ssh` sau.
- Không nhận pixel hay lệnh từ app QEAF vào SSH/console.

## 6. Kiểm thử

Offline:

```sh
bash build/build_dropbear.sh         # -> out/native/ssh/{dropbear,dropbearkey}
NATIVE_GUI=1 NATIVE_SSH=1 bash build/build_native_initramfs.sh
```

Đã kiểm tra initramfs: có Dropbear static aarch64, `/etc/passwd|shadow|group`,
5 service (`serviced`, `netd`, `console`, `shell`, `ssh`); **0 file `.apk`**,
**0 binary động**, không chuỗi Alpine.

Trên máy: cắm PC → `ssh root@192.168.42.1`, thử `help`, `usbmode`, `ps`, `log`.

## 7. Giới hạn & rollback

- Chưa có MTP/PTP, chưa có Wi-Fi/Bluetooth trong nhánh native.
- DHCP server chưa có test trên phần cứng thật; packet codec đã có unit test.
- Host key đổi mỗi lần boot (`-R`), mật khẩu mặc định là của ảnh dev.
- Rollback: flash lại boot từ `D:\backups\violet-pre-nova-native-20261219-141354`
  qua recovery; mã nguồn ở nhánh `feature/rust-native-userspace`.
