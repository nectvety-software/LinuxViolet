# HARDWARE TEST PLAN — violet

Ngày: 2026-12-16. Mọi lệnh dưới đây **chỉ đọc**, trừ các mục ghi rõ “ghi”.
Chạy trên máy thật qua SSH (`root@192.168.0.7` hoặc RNDIS 192.168.42.1) hoặc
serial COM. Công cụ nào không có thì ghi UNKNOWN, không cài trong lúc test.

## 0. Chuẩn bị

```sh
uname -a
cat /proc/cmdline
sha256sum /usr/bin/nova-files /usr/bin/nova-shell /usr/bin/nova-browser-c
```

Lưu boot image SHA-256 đang chạy + `out/boot-novalinux.prev.img` trước mọi lần flash.

## 1. Script tự động

Bộ script read-only nằm ở `tools/diagnostics/` (xem `HARDWARE_DIAGNOSTICS.md`):

```sh
sh tools/diagnostics/audit-hardware.sh           # tất cả, in ra màn hình
sh tools/diagnostics/generate-report.sh /tmp/audit  # ghi log vào thư mục
```

Chạy được cả trên máy (busybox) và trong WSL (bash).

## 2. Test theo subsystem

| # | Subsystem | Lệnh | Kỳ vọng | Điều kiện pass | Cần người dùng |
|---|---|---|---|---|---|
| T1 | Display | `cat /sys/class/drm/card0/*/status`; mở app bất kỳ | 1080×2340, có ảnh | Khung hình đúng, không tearing | Có (nhìn màn hình) |
| T2 | Backlight | `cat /sys/class/backlight/panel0-backlight/{brightness,max_brightness}` | 0–4095 | Đổi độ sáng trong Settings thấy khác biệt | Có |
| T3 | Touch | `cat /proc/bus/input/devices \| grep -A2 NVT`; chạm icon | event1, phản hồi | Mở app, vuốt, pinch | Có |
| T4 | Phím cứng | bấm Power ngắn / giữ 3 s / Volume | màn hình tắt-mở; menu nguồn 5 mục; HUD âm lượng | Menu đủ nhãn 5 mục | Có |
| T5 | Menu nguồn | giữ Power 3 s, chọn Ngủ | vào sleep, bấm Power thức | Screen tắt rồi thức; `/tmp/shell.log` không có `failed to suspend: error -16` | Có |
| T6 | Wi-Fi | `ip addr show wlan0`; `wpa_cli status` | IP + SSID | Có IP ≤2 phút sau boot; 3 lần reboot | Có (reboot) |
| T7 | Wi-Fi 5 GHz/hotspot | `iw dev wlan0 scan \| grep 5[0-9][0-9][0-9] MHz`; (hotspot cần hostapd) | Thấy BSS 5 GHz; hotspot | Nếu chưa có hostapd → UNKNOWN, không FAIL | Có |
| T8 | Bluetooth | `bluetoothctl show`; `bluetoothctl scan on` | Controller có BD_ADDR, scan thấy | A2DP/HID sau khi ghép | Có (tai nghe BT) |
| T9 | Audio tai nghe | cắm tai nghe; `speaker-test -D hw:0,0 -t sine -f 440 -l 1` | PCM RUNNING, nghe tone | Nghe được; tai nghe khác giắc | Có |
| T10 | Loa ngoài | bỏ tai nghe; `tinymix` tìm control loa; `tinyplay file.wav` | nghe tone ở loa | Nghe được | Có |
| T11 | Mic | `tinycap /tmp/mic.wav 3` (nếu có tinycap) rồi `aplay /tmp/mic.wav` | có dữ liệu, không im lặng | Nghe lại tiếng nói | Có |
| T12 | Camera nội bộ | `camctl nodes`; `camctl probe 1 imx586` (qua serial) | sensor chip id | Không treo; nếu chạy `capture` phải có RAW10 hợp lệ | Có (serial) |
| T13 | Camera UVC | cắm webcam OTG; `ls /dev/video*`; mở nova-camera | thêm video node | Preview/chụp được | Có (webcam) |
| T14 | USB MTP | cắm cáp; chọn Truyền tệp; trên PC copy 1 thư mục | Windows nhận “NovaLinux violet” | Copy xong, hash khớp | Có (PC) |
| T15 | USB RNDIS/ACM | `ip addr show rndis0`; SSH/COM | 192.168.42.1 + COM | SSH được | Có |
| T16 | USB OTG host | cắm adapter OTG + webcam/chuột | extcon host, thiết bị hiện | có `/dev/video*` hoặc input chuột | Có |
| T17 | eMMC | `lsblk`; `df -h /opt`; `cat /sys/block/mmcblk0/size` | ~116 GB, /opt rw | ghi thử file và đọc lại | Không |
| T18 | microSD | `lsblk \| grep mmcblk1` | mmcblk1 khi có thẻ | mount `/mnt/sdcard` | Có (thẻ) |
| T19 | Pin/sạc | `cat /sys/class/power_supply/battery/{capacity,status,voltage_now,temp}` | giá trị hợp lý | Cắm/rút cáp thấy status đổi | Có |
| T20 | Suspend/power | menu nguồn → Ngủ; đo dòng idle 10 phút | vào sleep, wake; dòng giảm | Đạt 3/3 lần | Có |
| T21 | Thermal | `for z in /sys/class/thermal/thermal_zone*; do cat $z/type $z/temp; done` | nhiều zone | Nhiệt độ thay đổi khi tải | Không |
| T22 | Sensors | `ls /sys/bus/iio/devices`; đọc `in_accel_*`, `in_illuminance_*` | có accel/light | Mẫu thay đổi khi nghiêng/che sáng | Có |
| T23 | GNSS | `ls /dev/gnss*`; (nếu có) `gpsd`/`qmicli --loc-*` | có fix | Toạ độ hợp lệ | Có (ngoài trời) |
| T24 | Modem/SIM | `ls /dev/subsys_modem /dev/smdcntl8`; `qmi_uim_probe` | UIM result=0 | SIM nhận, SMS/data nếu stack có | Có (SIM) |
| T25 | RTC | `cat /sys/class/rtc/rtc0/since_epoch`; `date` | RTC ~1970 nếu chưa NTP | Sau `time-sync`, date đúng | Không |
| T26 | Fingerprint | `ls /dev/fpc1020`; `ls /sys/bus/platform/drivers/fpc1020` | driver có; node? | Nếu có HAL mới test mở khoá | Có |
| T27 | IR | `ls /dev/lirc* /sys/class/rc` | chưa có ở audit | Nếu có driver, dùng remote thử | Có |
| T28 | Vibration | `nova-hw vibrate 200` | rung | Cảm nhận rung | Có |
| T29 | Torch | `nova-hw torch on` rồi `off` | đèn sáng/tắt | Nhìn thấy | Có |
| T30 | GPU | `cat /sys/class/kgsl/kgsl-3d0/gpu_model`; `nova-hw gpu` | Adreno612v1, freq | Không tuyên bố acceleration nếu chưa đo FPS | Không |

## 3. Tiêu chí nghiệm thu chung

- Mỗi test có: lệnh, output thật, thời điểm, SHA-256 boot image, điều kiện
  (pin/sạc, phụ kiện), pass/fail.
- Chỉ dùng nhãn VERIFIED khi đạt E7–E8 của `HARDWARE_AUDIT.md` §1.
- Không test nào được phép ghi vào `userdata`, `modem`, `fsg`, `modemst*`.
- Nếu treo máy: giữ serial, khởi động lại bằng phím nguồn ~10 s; ghi lại log.

## 4. Mẫu báo cáo kết quả

```
Test: T8 Bluetooth controller
Boot image: 18017c73…
Thời điểm: 2026-12-16 10:00 +07
Lệnh: bluetoothctl show
Output: ...
Kết quả: PASS / FAIL / UNKNOWN
Ghi chú: ...
```
