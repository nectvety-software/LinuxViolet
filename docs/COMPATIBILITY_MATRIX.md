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
| Đồ họa GPU | kgsl 3D | Legacy rootfs: Vulkan Turnip KGSL + Vulkan loader 1.4.363 + Mesa Zink/EGL/GLES2 (`libEGL.so.1`, `libGLESv2.so.2`, `libgallium`) — OpenGL ES 3.2 chạy qua Zink (`VQG_BACKEND=gles`), UI mặc định CPU | dma-buf→KMS để UI dùng GPU (hiện chậm hơn CPU do readback) | OK (GLES/EGL + Vulkan) / PARTIAL (UI CPU) |
| Sạc, pin, USB | charger QG/SMB, dwc3 | USB gadget Rust (charge/tether/debug/MTP/PTP), Rust `nova-mtp` responder, `usb-mode` wrapper `sh` + `.bin`, DHCP; gauge đọc sai ~2% | test Windows MTP/PTP thật, hiệu chỉnh gauge | PARTIAL |
| Bộ nhớ | eMMC sdhci, ext4/vfat | GPT Rust → mount userdata `/opt`; `nova-storage` statvfs/mount | fsck, quota | OK |
| Cảm biến | IIO chỉ VADC; SSC trên ADSP | `nova-drives` HAL census (Rust) | sensor daemon SSC | MISSING |
| Xoay | drv-sensors rotation (Rust) | Xoay tay trong shell | dữ liệu accelerometer | PARTIAL |
| Đèn pin | LED class (`led:torch_0`) | Console `torch on/off` (nova-device LED class, ghi brightness + switch) | UI tile native | OK |
| Phím nguồn, âm lượng | qpnp-pwrkey, evdev | Kernel xử lý; console/init nhận signal | map phím trong UI native | OK |
| Bluetooth | hci_qca UART | `nova-btattach` (Rust), `bluetoothctl` (Rust MGMT/L2CAP), `nova-bt` (console), firmware plumbing (`hardware.rs`); đo trên máy: `hci0` có trong sysfs nhưng MGMT index list rỗng → `nova-bt: no Bluetooth controller` | WCN3990 `qca_setup` trong kernel (firmware/GPIO) | PARTIAL |
| Wi-Fi | qcacld WLAN | Rust `nova-qrtr-ns`, `nova-wlfwprobe`/WLFW QMI, `nova-wifid`, `wifi-join`, `wpa_cli`, DHCP; firmware aliases `/lib/firmware/image` cho pd-mapper/PIL; `wpa_supplicant` upstream 2.11 build musl. **Đo trên máy 2026-12-21:** `wlan0` up, WPA2 tới `TOTOLINK_A720R`, DHCP `192.168.0.7`, NTP OK; SSH qua Wi-Fi `root@192.168.0.7` hoạt động | trang Wi-Fi của shell (đang dùng script cũ) | OK (backend) / PARTIAL (UI) |
| Rung | haptics PMIC | Console `vibrate [ms]` (nova-device LED haptics: duration + activate) | UI feedback native | OK |
| Âm thanh | ASoC WCD937x + ADSP | Rust `nova-aplay`, `aplay`/`arecord`/`volume-set`, `nova-audio-route`, `audio-route` (ALSA-uAPI PCM/mixer; C probe against SM6150 4.14 headers), ADSP boot + read-only firmware aliases + TAS2563 overlay firmware | verify card and routes on violet; correct ADSP source if needed | PARTIAL |
| Camera | Spectra cam-isp | - | camera app/service native | MISSING |
| Chế độ ngủ sâu | Kernel suspend (DWC3/USB) | - | quản lý suspend trong init | MISSING |
| GPS | GNSS subsystem | - | GNSS daemon | MISSING |
| Hồng ngoại | drv-ir (Rust, drives-rs) | HAL census | app điều khiển | MISSING |
| Giắc tai nghe | WCD codec detect | - | routing userspace | MISSING |
| Cuộc gọi, SMS, data | modem QMI/PIL | Firmware modem mount trong `hardware.rs` | QMI telephony daemon (drv-telephony có model) | MISSING |
| Tần số CPU | cpufreq | `nova-init` đặt `schedutil` | chính sách nhiệt | OK |
| Vân tay | FPC1020 TEE (`fpctzapp` qua `/dev/qseecom`) | `nova-fingerprint` (daemon socket `/tmp/nova-fpd.sock`): enroll/verify/list/remove, DB `/opt/state/fingerprint/db.bin`; nối Cài đặt → Face ID & Mật mã, khoá màn hình, khoá ứng dụng, cổng Kho bảo mật (legacy rootfs) | nghiệm thu bằng ngón tay thật; DB chưa có TEE bảo vệ thêm | PARTIAL |
| Đài FM | WCN3990 FM-HCI (UART BT `0x11`/`0x14`, wake `0xFD`) | `qca-fm` V4L2 `/dev/radio0` + mux `hci_qca` + tiền nạp `qca-fwload` + `fmctl`; `out/boot-novalinux-fm.img` (chưa flash) | flash ảnh mới để nghiệm thu `/dev/radio0`; nối audio SLIMbus (`INTERNAL_FM_RX` + `btfm_fm_slim_tx`); cần tai nghe làm anten | DRIVER BUILT (chưa flash) |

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

## Đo trên máy 2026-12-23 (cập nhật từ nhánh phát triển)

- **GPU Adreno 612: PARTIAL** - Turnip (Vulkan 1.3, KGSL) cross-build aarch64 musl
  chạy trên máy: `Turnip Adreno (TM) 612`, `vkCreateDevice`, submit + fence +
  readback `0xdeadbeef` (GPU EXECUTION VERIFIED); **QEAF GPU API v12** qua IPC
  helper: `V12-INFO rc=0`, `V12-FILL rc=0 first=0xdeadbeef`. Chưa có WSI.
- **Âm thanh/tai nghe**: `nova-jackd` (Rust) tự route tai nghe ↔ loa/mic theo
  `HPH Type`; mixer/PCM Rust chạy trên sound card thật.
- **Bluetooth**: `hci0` có nhưng MGMT không controller (`no Bluetooth controller`)
  - blocker WCN3990 firmware/GPIO ở kernel.
- **Camera**: IMX586 stream + ISP started; CSID báo lỗi RX nên chưa có frame;
  `nova-camraw` (Rust) giải RAW10 và hiển thị.
- **Wi-Fi OK** (WPA2, DHCP, NTP, SSH), **pin** gauge kẹt 2% (hiển thị OCV 100%).
- **Cập nhật 2027-01-01 (nhánh main, ảnh legacy Alpine):** OpenGL ES/EGL chạy
  qua **Mesa Zink trên Turnip-KGSL** — EGL 1.5, `GL_RENDERER=zink Vulkan
  1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`, `OpenGL ES 3.2 Mesa 26.3.2`;
  `egl_info`/`gles_frame_test`/`vqg_gles_test` PASS khi đặt `VQG_BACKEND=gles`
  (21–24 FPS GPU vs 69 FPS CPU ở 720×1560 ⇒ UI vẫn CPU); vân tay enroll/verify
  qua `nova-fingerprint` + Kho bảo mật `nova-vault` (chi tiết:
  `GPU_CPU_AUDIT_2026-12-31.md` §6, `fingerprint.md`, `face-id.md`).
