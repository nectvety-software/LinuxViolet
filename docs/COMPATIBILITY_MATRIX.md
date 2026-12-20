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
| Đồ họa GPU | kgsl 3D | Không có userspace GPU (Mesa/Vulkan không có) → render CPU | Mesa/Vulkan hoặc tận dụng kgsl | PARTIAL |
| Sạc, pin, USB | charger QG/SMB, dwc3 | USB gadget Rust (charge/tether/debug), DHCP; gauge đọc sai ~2% | hiệu chỉnh gauge | PARTIAL |
| Bộ nhớ | eMMC sdhci, ext4/vfat | GPT Rust → mount userdata `/opt`; `nova-storage` statvfs/mount | fsck, quota | OK |
| Cảm biến | IIO chỉ VADC; SSC trên ADSP | `nova-drives` HAL census (Rust) | sensor daemon SSC | MISSING |
| Xoay | drv-sensors rotation (Rust) | Xoay tay trong shell | dữ liệu accelerometer | PARTIAL |
| Đèn pin | LED class (`led:torch_0`) | Chưa có lệnh native | `nova-hw` Rust / console `torch` | MISSING |
| Phím nguồn, âm lượng | qpnp-pwrkey, evdev | Kernel xử lý; console/init nhận signal | map phím trong UI native | OK |
| Bluetooth | hci_qca UART | Firmware plumbing trong `nova-init` (`hardware.rs`) | BlueZ hoặc daemon Rust | MISSING |
| Wi-Fi | qcacld WLAN | Firmware plumbing + QRTR cần thêm | wpa_supplicant/nl80211 Rust | MISSING |
| Rung | haptics PMIC | - | dịch vụ rung Rust | MISSING |
| Âm thanh | ASoC WCD937x + ADSP | ADSP boot trong `hardware.rs` | ALSA/BlueALSA hoặc Rust audio | MISSING |
| Camera | Spectra cam-isp | - | camera app/service native | MISSING |
| Chế độ ngủ sâu | Kernel suspend (DWC3/USB) | - | quản lý suspend trong init | MISSING |
| GPS | GNSS subsystem | - | GNSS daemon | MISSING |
| Hồng ngoại | drv-ir (Rust, drives-rs) | HAL census | app điều khiển | MISSING |
| Giắc tai nghe | WCD codec detect | - | routing userspace | MISSING |
| Cuộc gọi, SMS, data | modem QMI/PIL | Firmware modem mount trong `hardware.rs` | QMI telephony daemon (drv-telephony có model) | MISSING |
| Tần số CPU | cpufreq | `nova-init` đặt `schedutil` | chính sách nhiệt | OK |
| Vân tay | FPC/Goodix (partial) | - | HAL/userspace | MISSING |
| Đài FM | drv radio | - | daemon FM | MISSING |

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

## Nguyên tắc còn lại

Các mục MISSING cần daemon hoặc app viết bằng Rust (hoặc build từ source
upstream với musl của dự án). Không dùng lại gói Alpine, không copy binary
từ APK vào ảnh native. Kernel driver và firmware Qualcomm được giữ nguyên.
