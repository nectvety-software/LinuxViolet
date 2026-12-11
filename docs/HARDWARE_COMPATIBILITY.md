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
| Phím cứng | VERIFIED | `/dev/input/event2` (POWER 116, VOLUMEUP 115, VOLUMEDOWN 114) | Tổ hợp VOLUME+POWER đã có trong launcher |
| DRM/KMS page flip | VERIFIED | Log `flip: ok`; double buffer mem/mem2 | Không có vsync event cho app; flip chờ vblank |
| GPU Adreno 612 | BLOCKED | `/sys/class/kgsl/kgsl-3d0` tồn tại, thermal `gpu-usr` | Không có userspace GLES/Vulkan; UI CPU |
| RAM | VERIFIED | `MemTotal 5.674.876 kB`, available ~5.4 GB | Chưa có memory pressure/compaction test |
| CPU | VERIFIED | 8 core, `scaling_cur_freq` đọc được | Chưa có governor policy do OS quản lý |
| Wi-Fi WCN3990 | VERIFIED | `wlan0` UP `192.168.0.19`, SSID `TOTOLINK_A720R`, `/tmp/wifi-up.log` done | WEP/hotspot/SSID ẩn chưa có; modem restart có thể reboot máy |
| Bluetooth WCN3990 | BLOCKED | `hci0` có nhưng `bluetoothctl show` = "No default controller" | Cần port reset/baud/TLV; regulator và reset GPIO thiếu trong DT |
| Audio nội bộ (ADSP/WCD937x/TAS2563) | BLOCKED | `/proc/asound/cards` = no soundcards; `tinymix: no card` | ADSP PDR "service in use"; cần ACDB/APR/mixer |
| Audio A2DP | IMPLEMENTED | `bluealsad -p a2dp-source` đang chạy | Chưa thể kiểm chứng khi BT không có controller |
| Microphone/loa/headphone | MISSING | Không có soundcard | Phụ thuộc audio nội bộ |
| Camera nội bộ (IMX586…) | BLOCKED | Node `cam-req-mgr`, `cam_sync`; cần CamX HAL Android | Không khả thi trên musl initramfs; hướng UVC |
| Camera UVC | IMPLEMENTED | `nova-camera`, `/dev/video*`; chưa cắm webcam lúc audit | Cần test preview/chụp/quay với webcam thật |
| Video/rotator | PARTIAL | `sde_rotator` node tồn tại | Chưa có API userspace dùng |
| Pin/charging | PARTIAL | `capacity=14`, `Charging`, 4.423 V, 40.6 °C, `health=Good` | Chưa có policy sạc/giới hạn; chỉ đọc sysfs |
| Thermal | VERIFIED | Nhiều `thermal_zone*` đọc được (CPU/GPU/modem/wlan/display) | Chưa có daemon phản ứng |
| Suspend/Resume | BLOCKED | cmdline `lpm_levels.sleep_disabled=1` | Chỉ screen sleep ở launcher; chưa suspend kernel |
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
| Vibration | MISSING | Chưa có driver/daemon trong repo | Cần kiểm tra `qcom,haptics`/gpio |
| GNSS/cell定位 | MISSING | — | — |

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
