# COMPATIBILITY_MATRIX - phần cứng Redmi Note 7 Pro trên Nova Native

Đối chiếu danh sách tính năng yêu cầu với những gì có trong userspace Rust
(`native/`) và kernel 4.14 hiện tại. **Không có Alpine** trong bất kỳ mục nào
dưới đây; daemon ngoài (nếu có) phải build từ source upstream với musl/zig
của dự án.

Trạng thái: **OK** = chạy được trong ảnh native; **PARTIAL** = có nền tảng
nhưng chưa đủ; **MISSING** = chưa có userspace; **LEGACY** = chỉ có trong hệ
Alpine cũ (không dùng cho native).

| Tính năng | Kernel/driver | Native userspace hiện tại | Cần thêm | Trạng thái |
|---|---|---|---|---|
| Màn hình | DRM/KMS MSM SDE + DSI nt36672a | `nova-ui` DRM backend (dumb buffer, SETCRTC) + shell VQGraphies | - | OK |
| Cảm ứng | nvt touch (`xiaomi-touch`) evdev | `nova-ui` đọc evdev trực tiếp | gesture đa chạm đầy đủ | OK |
| Đồ họa GPU | kgsl 3D | Turnip (Vulkan 1.3, KGSL backend) cross-build aarch64 musl; **GPU thực thi đã xác minh** (`vkCmdFillBuffer` → fence → readback `0xdeadbeef`) và **QEAF GPU API v12** (`gpu_info`/`gpu_fill_test`) chạy qua IPC helper. Chưa có WSI/swapchain, chưa có backend GPU cho engine | WSI ra DRM, backend GPU VQEAFEngine | PARTIAL |
| Sạc, pin, USB | charger QG/SMB, dwc3 | USB gadget Rust (charge/tether/debug/MTP/PTP), Rust `nova-mtp` responder, `usb-mode` wrapper `sh` + `.bin`, DHCP; gauge đọc sai ~2% nhưng hiển thị đã hiệu chỉnh OCV (`hw` báo 100% khi 4,426 V) | test Windows MTP/PTP thật, hiệu chỉnh gauge | PARTIAL |
| Bộ nhớ | eMMC sdhci, ext4/vfat | GPT Rust → mount userdata `/opt`; `nova-storage` statvfs/mount | fsck, quota | OK |
| Cảm biến | IIO chỉ VADC; SSC trên ADSP | `nova-drives` HAL census (Rust) | sensor daemon SSC | MISSING |
| Xoay | drv-sensors rotation (Rust) | Xoay tay trong shell | dữ liệu accelerometer | PARTIAL |
| Đèn pin | LED class (`led:torch_0`) | Console `torch on/off` (nova-device LED class, ghi brightness + switch) | UI tile native | OK |
| Phím nguồn, âm lượng | qpnp-pwrkey, evdev | Kernel xử lý; console/init nhận signal | map phím trong UI native | OK |
| Bluetooth | hci_qca UART | `nova-btattach` (Rust), `bluetoothctl` (Rust MGMT/L2CAP), `nova-bt` (console), firmware plumbing (`hardware.rs`); đo trên máy: `hci0` có trong sysfs nhưng MGMT index list rỗng → `nova-bt: no Bluetooth controller` | WCN3990 `qca_setup` trong kernel (firmware/GPIO) | PARTIAL |

## Đo trên máy 2026-12-22 (console + SSH qua USB/Wi-Fi)

- `hw`: `battery-gauge 2%` nhưng hiển thị **100%** (OCV 4.426 V), Charging, charger 1,
  usb-mode debug, **wifi up**, `bt n/a`, `gpu Adreno612v1`, cpu-gov schedutil,
  backlight 4028; adsp/modem/cdsp **ONLINE**, venus/ipa_fws/a612_zap OFFLINING.
- `gpu`: Adreno612v1, busy 0%, 290 MHz (max 845), governor msm-adreno-tz.
- `mixer list`: đọc hàng trăm control ALSA thật của sound card SM6150.
- `nova-cam list`: `video2 sde_rotator` (capture), `video32/33 msm_vidc vdec/venc`.
- `nova-hwd jack`: `HPH Type` 0→1 khi cắm tai nghe (không có EV_SW device).
- `nova-telephony status`: DMS/NAS/UIM có, LOC không; `IMEI=865326047621035`;
  NAS "Đang tìm mạng" (không SIM); UIM card status toàn 0xFF.
- `nova-bt info`: no Bluetooth controller (dù `/sys/class/bluetooth/hci0` tồn tại).
- `nova-hwd sleep`: power states `freeze mem`, 39 wakeup source; suspend → EBUSY.
- Wi-Fi: `wlan0` WPA2 `TOTOLINK_A720R`, DHCP `192.168.0.7`, NTP; SSH qua Wi-Fi chạy.
- Uptime dài (không còn chu kỳ reboot ~1 phút) tại thời điểm đo.

## Đo trên máy 2026-12-23 (GPU userspace)

- Turnip (Vulkan, KGSL backend) chạy trên Adreno 612: `vkCreateInstance` → 1 physical
  device **"Turnip Adreno (TM) 612"**, Vulkan **1.3.363**, vendor `0x5143`.
- GPU thực thi: `vkCreateDevice` OK, buffer 4096 B qua KGSL, `vkCmdFillBuffer(0xDEADBEEF)`,
  fence OK, readback **1024/1024 word = 0xdeadbeef** → `GPU EXECUTION VERIFIED`.
- **QEAF GPU API v12** end-to-end: `gpu_info` → `vendor=0x5143 api=0x0040316b
  drv=Turnip/KGSL dev=Turnip Adreno (TM) 612`; `gpu_fill_test` → `rc=0 first=0xdeadbeef`.
- Chưa có WSI/swapchain (frame GPU chưa ra panel); backend GPU cho VQEAFEngine chưa làm.
- **Âm thanh/tai nghe**: service `nova-jackd` (Rust) theo dõi mixer `HPH Type` mỗi 500 ms và tự route tai nghe ↔ loa/mic; `mixer list/get/set` chạy trên sound card thật.
- **Bluetooth**: `hci0` có trong sysfs nhưng MGMT không có controller (`nova-bt: no Bluetooth controller`) - blocker WCN3990 firmware/GPIO ở kernel.
| Wi-Fi | qcacld WLAN | Rust `nova-qrtr-ns`, `nova-wlfwprobe`/WLFW QMI, `nova-wifid`, `wifi-join`, `wpa_cli`, DHCP; firmware aliases `/lib/firmware/image` cho pd-mapper/PIL; `wpa_supplicant` upstream 2.11 build musl. **Đo trên máy 2026-12-21:** `wlan0` up, WPA2 tới `TOTOLINK_A720R`, DHCP `192.168.0.7`, NTP OK; SSH qua Wi-Fi `root@192.168.0.7` hoạt động | trang Wi-Fi của shell (đang dùng script cũ) | OK (backend) / PARTIAL (UI) |
| Rung | haptics PMIC | Console `vibrate [ms]` (nova-device LED haptics: duration + activate) | UI feedback native | OK |
| Âm thanh | ASoC WCD937x + ADSP | Rust `nova-aplay`, `aplay`/`arecord`/`volume-set`, `nova-audio-route`, `audio-route` (ALSA-uAPI PCM/mixer; C probe against SM6150 4.14 headers), ADSP boot + read-only firmware aliases + TAS2563 overlay firmware | verify card and routes on violet; correct ADSP source if needed | PARTIAL |
| Camera | Spectra cam-isp + UVC | `camctl` (C, đã vá scan + CDM flags + stride) chạy native: session/mem OK, **IMX586 probe + stream 4000×3000 RAW10**, CSIPHY, ISP IFE 1.7.0, **ISP started**, CDM submit OK; **CSID báo lỗi RX (err 6, status d000ff)** → chưa có frame. `nova-camraw` (Rust) giải RAW10 → hiển thị DRM. App native **`novacam`** (Rust, V4L2): preview, chụp **JPEG**, quay **MP4** (FFmpeg 9 dlopen, encoder `mpeg4`), `--raw` cho ảnh RAW của `camctl`; `nova-camera` (C) legacy | sửa CSID/PHY config (sinh blob CSID/VFE cho ISP INIT); test `novacam` với webcam UVC thật | PARTIAL |
| Chế độ ngủ sâu | Kernel suspend (DWC3/USB) | `nova-hwd sleep` đọc `/sys/power/state` (`freeze mem`) và 39 wakeup source; `suspend --yes` trả **EBUSY** (còn wake lock) | gỡ wake lock, policy idle | BLOCKED |
| GPS | GNSS subsystem | - | GNSS daemon | MISSING |
| Hồng ngoại | drv-ir (Rust, drives-rs) | HAL census | app điều khiển | MISSING |
| Giắc tai nghe | WCD codec detect | `nova-hwd jack` đọc mixer MBHC: `HPH Type` 0→1 khi cắm tai nghe (đã test thật) | routing tự động theo jack | PARTIAL |
| Cuộc gọi, SMS, data | modem QMI/PIL | Firmware modem mount trong `hardware.rs` | QMI telephony daemon (drv-telephony có model) | MISSING |
| Tần số CPU | cpufreq | `nova-init` đặt `schedutil` | chính sách nhiệt | OK |
| Vân tay | FPC/Goodix (partial) | - | HAL/userspace | MISSING |
| Đài FM | drv radio | `nova-hwd fm` (V4L2) - đo trên máy: không có `/dev/radio0` | kernel cần bật driver V4L2 radio (hiện chỉ có `btfm_slim_wcn3990` đường audio) | MISSING |

## Ứng dụng hệ thống / QEAF

- Shell VQGraphies và QEAF runtime chạy trên nền native.
- `/bin/sh` = **dash 0.5.12** build từ upstream với musl/zig (không BusyBox), nên
  `run.sh` của app QEAF chạy được.
- Các app hệ thống **static** (Files, Gallery, Music, Camera, Browser C,
  Wallpaper, Calendar, Weather, IoT, AI, MCP, Media, Music player, nova-hw,
  camctl, mediactl) được đóng vào initramfs; app **động** (nova-video-bin,
  nova-livewall-bin) bị bỏ qua vì cần thư viện Alpine - sẽ thay bằng build musl
  của dự án.
- Trạng thái: **PARTIAL** - đa số app mở được, còn app động và Wi-Fi.

## Đã có trong lần bring-up này

- `hardware.rs` (nova-init): mount modem/bluetooth firmware (vfat ro, GPT Rust),
  symlink vào `/lib/firmware`, boot ADSP/CDSP qua sysfs, đặt CPU governor
  `schedutil`, bật power control I2C cho touch, khởi tạo backlight.
- `nova-drives hal` chạy như service `hal`, ghi census driver/firmware vào
  `/opt/state/services/hal.log`.
- Console native: `hw` in nhanh trạng thái display/pin/CPU/GPU/Wi-Fi/BT và
  các subsystem Qualcomm.

## Đo trên máy 2026-12-21 (qua console và SSH Wi-Fi)

- `hw`: `display connected`, `wifi up`, `bt n/a`, `modem ONLINE`, `adsp/cdsp ONLINE`,
  `gpu Adreno612v1`, `cpu-gov schedutil`.
- `gpu`: KGSL thật - `busy=0%`, `freq=290 MHz`, `max=845 MHz`,
  `governor=msm-adreno-tz`, `gpubusy=0 0`.
- `torch on/off`: tìm thấy `/sys/class/leds/led:torch_0` → đèn pin sáng/tắt.
- `vibrate 200`: motor rung chạy qua LED haptics.
- `mixer list`: đọc hàng trăm control ALSA thật của sound card SM6150.
- `fm status`: không có `/dev/radio0` → FM chưa hỗ trợ ở kernel này.
- `nova-bt info`: `no Bluetooth controller` dù `/sys/class/bluetooth/hci0` tồn tại.
- Wi-Fi: `wlan0` kết nối WPA2, DHCP `192.168.0.7`, NTP; SSH qua Wi-Fi chạy.
- `/proc/uptime` = **522 s** khi kiểm tra → lỗi tự khởi động lại sau ~1 phút
  không tái diễn; nghi liên quan bất ổn USB/sạc (pin báo 2%) hơn là lỗi init.

## Nguyên tắc còn lại

Các mục MISSING cần daemon hoặc app viết bằng Rust (hoặc build từ source
upstream với musl của dự án). Không dùng lại gói Alpine, không copy binary
từ APK vào ảnh native. Kernel driver và firmware Qualcomm được giữ nguyên.
