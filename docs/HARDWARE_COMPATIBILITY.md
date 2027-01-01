# HARDWARE COMPATIBILITY — NovaLinux (violet)

Thiết bị: Xiaomi Redmi Note 7 Pro, `violet`, SM6150 (Snapdragon 675),
Adreno 612, RAM 6 GB (máy audit), màn hình 1080×2340.

Bảng dưới chỉ dùng trạng thái có bằng chứng. Các mục ghi "theo tài liệu" là
đã từng đo trong quá trình phát triển nhưng không đo lại trong audit
2026-12-10.

| Phần cứng | Trạng thái | Bằng chứng | Hạn chế / kiểm thử tiếp theo |
|---|---|---|---|
| Display AMOLED 1080×2340 | VERIFIED | `drm: conn=28 crtc=108 mode=1080x2340x60`; backlight 4095 | Chỉ dumb buffer; chưa có HDR/rotation runtime |
| Backlight | VERIFIED | `/sys/class/backlight/panel0-backlight/brightness` = 4095 | Thang 0–4095; đọc/ghi thật |
| Touchscreen NVT | VERIFIED (theo tài liệu) | `/dev/input/event1`, launcher phản hồi; I2C runtime-PM bị tắt | Chưa đo multi-touch/gesture biên trong audit |
| Phím cứng | VERIFIED | `event0` POWER 116, `event2` VOLUMEUP 115/VOLUMEDOWN 114; nova-shell: POWER tắt/mở màn hình, VOLUME chỉnh âm lượng (`/opt/state/volume`) | Tổ hợp phím chưa hỗ trợ |
| DRM/KMS page flip | VERIFIED | Log `flip: ok`; double buffer mem/mem2 | Không có vsync event cho app; flip chờ vblank |
| GPU Adreno 612 | PARTIAL | `/sys/class/kgsl/kgsl-3d0`: `Adreno612v1`, devfreq 845…290 MHz, governor `msm-adreno-tz`; Vulkan Turnip PASS (`pixel_check`, ~1393 fps) | GLES/EGL freedreno không khả thi (kernel chỉ có KGSL, không có drm/msm) → `gles_frame_test` fallback CPU; UI CPU |
| RAM | VERIFIED | `MemTotal 5.674.876 kB`, available ~5.4 GB | Chưa có memory pressure/compaction test |
| CPU | VERIFIED | 2 policy: 0–5 @300–1708 MHz, 6–7 @300–2016 MHz; nova-hw + Settings đổi governor (powersave/schedutil/performance) | Chưa có thermal throttling policy riêng |
| Wi-Fi WCN3990 | VERIFIED | `wlan0` UP `192.168.0.19`, SSID `TOTOLINK_A720R`, `/tmp/wifi-up.log` done | WEP/hotspot/SSID ẩn chưa có; modem restart có thể reboot máy |
| Bluetooth WCN3990 | VERIFIED (pair còn mở) | `hci0` `02:A9:B9:2A:EF:DC`, `btmgmt find` thấy 6–14 thiết bị LE, BD_ADDR cố định qua reboot | Chưa ghép đôi được thiết bị nào; Nokia225 trả HCI `0x04` Page Timeout |
| Audio nội bộ (ADSP/WCD937x/TAS2563) | BLOCKED | `/proc/asound/cards` = no soundcards; `tinymix: no card` | ADSP PDR "service in use"; cần ACDB/APR/mixer |
| Audio A2DP | IMPLEMENTED | `bluealsad -p a2dp-source` đang chạy | Chưa thể kiểm chứng khi BT không có controller |
| Microphone/loa/headphone | MISSING | Không có soundcard | Phụ thuộc audio nội bộ |
| Camera nội bộ (IMX586…) | BLOCKED | Node `cam-req-mgr`, `cam_sync`; cần CamX HAL Android | Không khả thi trên musl initramfs; hướng UVC |
| Camera UVC | IMPLEMENTED | `nova-camera`, `/dev/video*`; chưa cắm webcam lúc audit | Cần test preview/chụp/quay với webcam thật |
| Video/rotator | PARTIAL | `sde_rotator` node tồn tại | Chưa có API userspace dùng |
| Pin/charging | PARTIAL | `capacity=14`, `Charging`, 4.423 V, 40.6 °C, `health=Good` | Chưa có policy sạc/giới hạn; chỉ đọc sysfs |
| Thermal | VERIFIED | Nhiều `thermal_zone*` đọc được (CPU/GPU/modem/wlan/display) | Chưa có daemon phản ứng |
| Suspend/Resume | PARTIAL | nova-shell/nova-hw ghi `sleep_disabled` Y↔N (`/opt/state/deepsleep`); `/sys/power/state` = `freeze mem` | Chưa chạy thử `mem` và đo wakeup; cmdline vẫn `sleep_disabled=1` |
| Sensors (accel/gyro/prox/light) | MISSING | IIO chỉ có 2 VADC PMIC | Chưa có driver/daemon sensor |
| eMMC | VERIFIED | `/opt` p87 ext4 106.5 GB; mount rw | Chưa có fsck/health test |
| microSD | PARTIAL | Init có watcher exFAT/VFAT `/mnt/sdcard` | Chưa cắm thẻ trong audit |
| USB gadget RNDIS | VERIFIED | `rndis0` UP, DHCP server, SSH hoạt động | Tốc độ RNDIS chưa đo |
| USB ACM console | VERIFIED | getty `ttyGS0`; dùng COM trên Windows | Chưa test đồng thời với MTP |
| USB mode switch | IMPLEMENTED | `usb-mode` (configfs gadget) + sheet "Use USB for" | Chưa test teardown/rebuild lặp trên máy |
| USB host/OTG | PARTIAL | DWC3 + extcon có trong kernel; UVC cần OTG | Chưa đo role switch trong audit |
| MTP responder | IMPLEMENTED | `tools/mtp` (FunctionFS) + `usb-mode`; chọn chế độ trong sheet "Use USB for" | Test host PASS; chưa kiểm chứng truyền file trong audit |
| Modem/SIM | PARTIAL | Modem PIL-boot cho Wi-Fi; UIM probe từng trả result=0 | Chưa có voice/SMS; layout card status chưa kết luận |
| GNSS | MISSING | Không có daemon/tool | Cần GNSS engine + NMEA |
| Vibration | VERIFIED | `/sys/class/leds/vibrator/{duration,activate}` (max 100 ms/đơn vị); nova-hw `vibrate`, shell rung khi chạm | Biên độ cố định; chưa có pattern phức tạp |
| Flashlight | VERIFIED | `/sys/class/leds/led:torch_0|1/brightness` (0–900), `led:flash_0|1` (0–1500), `led:switch_0|1` (bật switch mới sáng thực); thư viện `org.novalinux.flashlight` (port `drv-power::flashlight`): 3-bit level, Torch/Flash loại trừ, derate nhiệt `pm6150l-tz` 1000/500/200 mA tại 60/80 °C; nova-hw `torch`, Control Center, màn hình khóa | Camera flash strobe chưa có UI; nhiệt độ lấy từ `pm6150l-tz` (fallback `pm6150-tz`) |
| GNSS/cell定位 | MISSING | — | — |

## Cập nhật audit 2026-12-16

Bảng trên giữ nguyên làm lịch sử (audit 2026-12-10). Các dòng đã đổi sau khi
đối chiếu kernel tree, `.config` đầy đủ và runtime hôm nay (chi tiết + bằng
chứng trong `HARDWARE_AUDIT.md`, `KERNEL_DRIVER_MATRIX.md`):

| Phần cứng | Trạng thái mới | Ghi chú |
|---|---|---|
| Touchscreen | VERIFIED | Driver bind thực tế là **NVT** (`NVTCapacitiveTouchScreen`, event1); FT8719 driver có build nhưng không dùng |
| Display | VERIFIED | Panel đang dùng: **NT36672A Shenchao** (cmdline `dsi_nt36672a_shenchao_vid_display`) |
| Audio nội bộ | PARTIAL | Soundcard `sm6150idpsndcar` **đã đăng ký**; tai nghe phát được (PCM RUNNING); loa TAS2563 và mic chưa |
| Wi-Fi | VERIFIED (có lỗi runtime) | wlan0 WPA2 + DHCP hoạt động; IPA WDI offload báo `ret=-14` khi nối lại; WCSS bring-up có lúc thất bại |
| Bluetooth | VERIFIED (pair còn mở) | `btqca.c` bỏ patch/NVM khi chip đã patch, `hci0` lên và quét LE được; BD_ADDR cố định từ `/opt/bluetooth/bdaddr` |
| MTP | VERIFIED | Windows nhận thiết bị; ~35–40 MB/s; hash khớp hai chiều |
| Suspend/Resume | PARTIAL | Runtime `fail=10 success=0`, `last_failed_dev=a600000.ssusb` errno −16. Root cause: unbind UDC ghi 0 byte (no-op); đã sửa ghi `"\n"` + kiểm tra UDC rỗng (chưa flash) |
| Fingerprint | PARTIAL | Phần cứng FPC1020 (cmdline `fpsensor=fpc`), driver kernel có, thiếu HAL/userspace |
| Sensors | MISSING | Chỉ VADC PMIC; IC khả dĩ LSM6DS3C + STK3X3X (theo LineageOS device info), chưa có driver Linux bind |
| GNSS | MISSING | Kernel không bật `CONFIG_GNSS`; modem GNSS có thể mở qua QMI LOC nếu có userspace |
| NFC | UNSUPPORTED/UNKNOWN | `CONFIG_NFC` không bật, không node; chưa có bằng chứng phần cứng |
| Camera nội bộ | PARTIAL | Node Spectra + sensor/actuator/flash/eeprom tồn tại; capture chưa chạy, `nova-camera` mới UVC |
| GPU userspace | PARTIAL | Vulkan Turnip over KGSL chạy (`kgsl_vk_probe` PASS); GLES/EGL freedreno → `backend=cpu fallback=OK` vì kernel 4.14 chỉ có KGSL, không có `drm/msm` GPU |

## 1. Quy trình kiểm chứng phần cứng

Mỗi mục khi muốn nâng lên VERIFIED phải có:

1. Lệnh đọc/ghi cụ thể và output thật (chép vào báo cáo milestone).
2. Thời điểm và bản build (SHA-256 boot image).
3. Điều kiện (sạc/pin, nhiệt độ, có cắm phụ kiện hay không).
4. Tiêu chí pass rõ ràng (ví dụ Wi-Fi: DHCP lease + ping + reconnect sau reboot).

## 2. Rủi ro phần cứng đã biết

- Modem restart có thể reboot cả máy; init đã tắt tự khởi động lại subsystem.
- Không có reset GPIO cho BT → tốc độ UART giữ trạng thái qua reboot.
- ADSP ở trạng thái "service in use" nhưng không tạo card; dễ nhầm là đã chạy.
- Camera nội bộ không thể hoạt động nếu không có HAL Android; không hứa hẹn.
