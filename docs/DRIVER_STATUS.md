# DRIVER STATUS — NovaLinux (violet)

Nguồn kernel: `/root/lineageos-src/kernel/xiaomi/sm6150` (LineageOS 4.14.357,
vendor SM6150). Repo chỉ chứa **fragment** `kernel/novalinux.config`; cấu hình
đầy đủ sinh từ `vendor/sdmsteppe-perf_defconfig` + `vendor/violet.config` +
fragment. Vì vậy các dòng "config" dưới đây chỉ ghi những gì thấy trong repo;
những mục khác phải kiểm tra lại trong `/root/build/violet-kernel/.config`.

## 1. Bảng driver

| Driver / subsystem | Config trong fragment | Firmware / DT | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|
| DRM/KMS MSM + fbdev | `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_FB=y` | DT panel + connector 28/CRTC 108 | VERIFIED | UI 1080×2340, flip ok |
| Backlight panel0 | — | `/sys/class/backlight/panel0-backlight` | VERIFIED | brightness 4095 |
| NVT touch (evdev) | — | I2C, `/dev/input/event1` | VERIFIED (tài liệu) | Tắt runtime-PM i2c 0..3 để tránh treo |
| gpio-keys / qpnp-pon | — | event0/event2 | VERIFIED | POWER 116, VOL 114/115 |
| USB gadget configfs | `CONFIG_USB_CONFIGFS_RNDIS/ACM/ECM/F_FS/MASS_STORAGE=y`, `CONFIG_U_SERIAL_CONSOLE=y` | UDC SM6150 | VERIFIED | rndis0 + ttyGS0 chạy |
| DWC3 + extcon (OTG) | — (vendor defconfig) | DT extcon | PARTIAL | Cần OTG host cho UVC; chưa đo role switch |
| Wi-Fi qcacld/icnss | vendor defconfig (built-in) | `wlanmdsp.mbn`, `bdwlan.bin`, `WCNSS_qcom_cfg.ini` | VERIFIED | wlan0 DHCP + wpa_supplicant |
| QRTR / GLINK / smem | vendor defconfig | modem subsystem | VERIFIED | `/dev/subsys_modem`, qrtr-ns log |
| WLFW client (`wlfwprobe`) | userspace | QRTR svc WLFW | VERIFIED | BDF/cal handshake; log wifi-up |
| BT HCI UART QCA | `CONFIG_BT_HCIUART=y`, `SERDEV`, `QCA`, `BT_HIDP`, `UHID` | `/dev/ttyHS0`, `crbtfw21.tlv`, `crnv21.bin` | BLOCKED | Chip trả HCI_Reset/QCA version; hci0 không có controller |
| BT patch baud | — | `kernel/qca-bt-init-speed.patch` | IMPLEMENTED | `init_speed = 0`, btattach tự dò 115200/3M; cần đo lại qca_setup |
| BlueZ | userspace | dbus + bluetoothd | PARTIAL | Daemon chạy, không có controller |
| BlueALSA A2DP | userspace | bluealsad | IMPLEMENTED | Chạy nền; chưa kiểm chứng vì BT |
| Techpack audio (ADSP/Bolero/WCD937x/TAS2563) | vendor defconfig (built-in) | `adsp.*`, ACDB | PARTIAL | Card 0 `sm6150idpsndcar` đăng ký sau khi nạp ADSP; route tai nghe WCD937x chạy (PCM `RUNNING`); còn ACDB cal + route loa TAS2563 |
| Camera CamX/Spectra | vendor defconfig | CamX HAL Android | BLOCKED | Không chạy trên musl; chỉ còn node cam-req-mgr/cam_sync |
| UVC | `CONFIG_MEDIA_USB_SUPPORT=y`, `CONFIG_USB_VIDEO_CLASS=y` | webcam USB | IMPLEMENTED | App V4L2 có; chưa cắm webcam |
| KGSL (Adreno 612) | vendor defconfig | `/dev/kgsl-3d0` | PARTIAL | Node + thermal + devfreq governor/freq; không có userspace GLES |
| IIO | — | PMIC VADC | PARTIAL | Chỉ có vadc; không accel/gyro/prox/light |
| power_supply (battery/charger) | vendor defconfig | qpnp QG | PARTIAL | capacity/status/voltage/temp/health; QG coi SOC SDAM lúc tắt máy là đúng trong 360 s sau reboot và DT thiếu `qcom,ocv-timer-expiry-min`, nên reboot nhanh giữ SOC cũ (pin đầy vẫn báo 14%). UI dùng `nv_batt_capacity()` ước lượng OCV khi lệch ở hai đầu dải |
| QPNP vibrator LDO | vendor defconfig | `/sys/class/leds/vibrator` | VERIFIED | `duration` + `activate`; nova-hw `vibrate` |
| WLED torch/flash | vendor defconfig | `/sys/class/leds/led:torch_*`, `led:flash_*` | VERIFIED | nova-hw `torch`, Control Center |
| cpufreq | vendor defconfig | `/sys/devices/system/cpu/*/cpufreq` | VERIFIED | nova-hw `cpu`, Settings chọn governor |
| Thermal | vendor defconfig | nhiều thermal_zone | VERIFIED | Đọc được CPU/GPU/modem/wlan/display |
| eMMC / ext4 | vendor defconfig | mmcblk0 | VERIFIED | `/opt` p87 ext4 rw |
| SD/MMC | vendor defconfig | mmcblk1 | PARTIAL | Watcher exFAT/VFAT có; chưa cắm thẻ |
| MTP FunctionFS | `CONFIG_USB_CONFIGFS_F_FS=y` | — | IMPLEMENTED | `tools/mtp` + `usb-mode` (charge/mtp/tether); test host PASS, chưa đo truyền trên máy |
| PIL (modem/adsp/cdsp/venus) | vendor defconfig | `/dev/subsys_*` | PARTIAL | Modem boot OK; ADSP nạp qua `/sys/kernel/boot_adsp/boot` → `ONLINE`; Venus chưa dùng |
| IPA | vendor defconfig | — | PARTIAL | Phục vụ modem/Wi-Fi path; chưa có data cellular |
| GNSS | — | — | MISSING | Không có driver userspace/daemon |

## 2. Chi tiết các driver bị chặn

### 2.1 Bluetooth WCN3990

- `bt_power` probe OK nhưng DT thiếu `qca,bt-vdd-*` và reset GPIO; regulator
  thực tế `pm6150l_l1/l2/l10` đang bật.
- Probe thô: `HCI_Reset` trả `04 0e 04 01 03 0c 00`; `0xfc00` trả vendor
  event + command complete.
- `btattach` tự dò speed; kernel patch đặt `init_speed=0`.
- Hiện trạng audit: `hci0` tồn tại, `bluetoothctl show` không có controller.
- Việc cần làm: xác minh `qca_setup` hoàn tất với firmware `crbtfw21.tlv` +
  `crnv21.bin`; nếu không, port logic WCN3990 (TLV download, baud switch,
  reset) từ mainline; bổ sung regulator/DT nếu cần.

### 2.2 Audio nội bộ

- Card `0 [sm6150idpsndcar]` đăng ký khi ADSP được nạp (init ghi
  `/sys/kernel/boot_adsp/boot = 1`; ADSP `ONLINE`). Trước đó ADSP kẹt
  `OFFLINING` và không có card.
- Route tai nghe WCD937x (`/usr/bin/audio-route`, chuỗi mixer của
  `mixer_paths_idp.xml`): `speaker-test -D hw:0,0` rc=0, PCM `state: RUNNING`;
  Chromium cũng mở được PCM này.
- Còn thiếu: ACDB calibration (`cal_block is NULL`) và route loa ngoài
  (DT IDP khai báo WSA, violet dùng TAS2563 trên MI2S). Xem `docs/audio.md` §3.
- Chưa được phép tuyên bố loa/mic hoạt động.

### 2.3 Camera

- Node `cam-req-mgr`, `cam_sync`, `sde_rotator` là phần CamX/SDE, không phải
  camera userspace dùng được.
- Không có HAL Android → camera trong máy không dùng được.
- Hướng khả thi: UVC (đã có app) hoặc tự viết pipeline V4L2/ISP (rất lớn).

### 2.4 GPU

- KGSL node và thermal có, nhưng không có Mesa/GLES cho Adreno 612 trên
  kernel 4.14 trong rootfs.
- UI hiện render CPU; mọi tuyên bố "tăng tốc GPU" phải kèm phép đo FPS/CPU.
- Điều khiển được: `devfreq/governor` (`msm-adreno-tz`, `performance`,
  `simple_ondemand`, `powersave`) và `devfreq/max_freq` (845…290 MHz) qua
  `nova-hw gpu`.

### 2.5 nova-hw (điều khiển phần cứng native)

`/usr/bin/nova-hw` (nguồn `tools/hw/nova-hw.c`) gom các giao diện sysfs thật:

- `status` — báo cáo tổng hợp (display, input, pin, CPU, GPU, thermal,
  storage, USB, radio, camera, NFC).
- `torch on|off|<0..900>`, `vibrate [ms]`.
- `battery`, `thermal`.
- `cpu [governor G|max kHz|performance|balanced|powersave]`.
- `gpu [governor G|max MHz|performance|auto]`.
- `storage`, `usb`, `sleep [on|off|now]`, `display [brightness N|rotation R]`,
  `sensor`, `radio`.

nova-shell dùng trực tiếp các node tương tự: Control Center có Wi-Fi,
Bluetooth, đèn pin, xoay, giao diện, khóa, trợ lý, nguồn; Settings có độ sáng,
âm lượng, chế độ CPU (cân bằng/tiết kiệm/hiệu năng), rung, ngủ sâu; phím
POWER tắt/mở màn hình, phím VOLUME chỉnh âm lượng.

## 3. Quy tắc cập nhật driver

1. Không sửa kernel nếu chưa có log `dmesg` trước/sau.
2. Mọi patch phải nằm trong repo (`kernel/*.patch` + mô tả cách áp dụng).
3. Config mới phải thêm vào `kernel/novalinux.config` nếu áp dụng được từ
   fragment; nếu vendor defconfig đã bật thì ghi chú rõ.
4. Sau khi đổi driver: build kernel, build rootfs/boot, test trên máy, lưu
   boot image tốt trước đó.
