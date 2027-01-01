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
| GPU Adreno 612 | PARTIAL | `/sys/class/kgsl/kgsl-3d0`: `Adreno612v1`, devfreq 845…290 MHz, governor `msm-adreno-tz`; Vulkan Turnip PASS (`pixel_check`, ~1393 fps); OpenGL ES 3.2 qua Mesa Zink trên Turnip-KGSL (`GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`), `VQG_BACKEND=gles` probe `gles_frame_test` `blit_rc=0`, `vqg_gles_test` 21–24 FPS (CPU 69 FPS) | UI vẫn render CPU mặc định vì GPU+readback chậm hơn; cần dma-buf→KMS thay `glReadPixels` để UI dùng GPU |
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
| Fingerprint | PARTIAL | FPC1020 (cmdline `fpsensor=fpc`); trustlet `fpctzapp` nạp qua `/dev/qseecom`; `nova-fingerprint` (daemon socket `/tmp/nova-fpd.sock`) enroll/verify/list/remove, DB `/opt/state/fingerprint/db.bin` (0600), rung khi chạm (2027-01-01); đã nối Face ID & Mật mã + Kho bảo mật `nova-vault`; chờ chạm ngón tay thật để nghiệm thu enroll/verify, chưa flash |
| Sensors | MISSING | Chỉ VADC PMIC; IC khả dĩ LSM6DS3C + STK3X3X (theo LineageOS device info), chưa có driver Linux bind |
| GNSS | MISSING | Kernel không bật `CONFIG_GNSS`; modem GNSS có thể mở qua QMI LOC nếu có userspace |
| NFC | UNSUPPORTED/UNKNOWN | `CONFIG_NFC` không bật, không node; chưa có bằng chứng phần cứng |
| Camera nội bộ | PARTIAL | Node Spectra + sensor/actuator/flash/eeprom tồn tại; capture chưa chạy, `nova-camera` mới UVC |
| GPU userspace | PARTIAL | Vulkan Turnip over KGSL chạy (`kgsl_vk_probe` PASS); **OpenGL ES/EGL qua Mesa Zink trên Turnip-KGSL** (`EGL 1.5`, `OpenGL ES 3.2 Mesa 26.3.2`, `VQG_BACKEND=gles` `gles_frame_test` `blit_rc=0`, `vqg_gles_test` 21–24 FPS vs CPU 69 FPS) — gallium `freedreno` không dùng (cần `drm/msm`); UI vẫn render CPU mặc định |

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

## 3. Đo lại trên máy 2027-01-01 (08:40 UTC+7)

Các bảng trên giữ nguyên làm lịch sử (audit 2026-12-10 / 16). Bảng dưới là
kết quả **đo trực tiếp** qua SSH (`root@192.168.42.1` RNDIS + `192.168.0.7`
Wi-Fi) trên kernel `4.14.357-openela-perf-ge03e5ba22586-dirty #10` (build
31/12 13:43 UTC), `uptime` 2 phút lúc đo; nguồn: `nova-hw status`,
`gpu-vk-probe`, `wpa_cli -i wlan0 status`, `bluetoothctl show`, `aplay -l`,
`ifconfig wlan0`, `/sys`, `/proc` và `dmesg`. Bảng tóm tắt cùng mốc thời gian
nằm ở `README.md` § «Trạng thái phần cứng».

| Phần cứng | Trạng thái đo 2027-01-01 | Bằng chứng / thay đổi so với bảng cũ |
|---|---|---|
| Display / touch / phím cứng | VERIFIED | `card0-DSI-1` (`nt36672a`), backlight `4095`, `event1` `NVTCapacitiveTouchScreen`, `event0` `qpnp_pon`, `event2` `gpio-keys` |
| CPU / cpufreq | PARTIAL | 8 CPU, `schedutil`; policy0 `1708800 kHz`, policy6 `2016000 kHz`; `min=max` sau reboot (fix 31/12 chưa bền) |
| RAM | VERIFIED | `MemTotal 5540 MB`, available `4066 MB`, swap 0 |
| Wi-Fi | VERIFIED | `wlan0` `192.168.0.7`, `TOTOLINK_A720R` WPA2-PSK/CCMP 2,4 GHz, `wpa_state=COMPLETED`, ping `192.168.0.1` mất 0% |
| Bluetooth | VERIFIED (controller) | `hci0` (`ttyHS0`), `02:A9:B9:2A:EF:DC`, `LinuxViolet-Phone`, Powered/Discoverable/Pairable, Audio Source; A2DP headset thật chưa thử |
| GPU KGSL + Vulkan Turnip | VERIFIED | `/dev/kgsl-3d0` `Adreno612v1`, `/dev/dri/card0` + `renderD128`; `gpu-vk-probe` `pixel_check=PASS`, 200 submit avg `0,297 ms` (~3365 fps), devfreq `290–845 MHz` |
| OpenGL ES / EGL (Zink + Turnip) | VERIFIED | EGL 1.5 + `OpenGL ES 3.2 Mesa 26.3.2`, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`; `egl_info` `EGL_GL_OK`, `VQG_BACKEND=gles gles_frame_test` `blit_rc=0 bad_samples=0`, `vqg_gles_test` 60 frame 21–24 FPS; gallium `freedreno` không dùng (cần `drm/msm`) | UI vẫn render CPU mặc định (GPU 21–24 FPS vs CPU 69 FPS ở 720×1560 do per-draw Zink + `glReadPixels`); chưa có WSI dma-buf→KMS |
| Audio nội bộ | PARTIAL | Card 0 `sm6150idpsndcar` **đã đăng ký** (không còn "no soundcards"), `aplay -l` playback, ADSP `ONLINE`, jack `event3/4/5`; loa TAS2563/ACDB cal + route UI còn thiếu |
| Pin / sạc | VERIFIED | `100% Full`, `4381 mV`, `27,0 °C`, `health=Good`, `usb=USB_CDP 4,78 V`; `nv_batt_capacity()` bù OCV (không còn `capacity=14`) |
| Thermal | VERIFIED | `nova-hw status` `max_temp=75,0 °C`; CPU zone 42–43 °C lúc đo |
| eMMC / `/opt` | VERIFIED | `mmcblk0p87` ext4 rw `11166 MB/109024 MB` (10%); `/` initramfs RAM |
| USB gadget | VERIFIED | `udc.state=configured`, RNDIS + `/dev/ttyGS0`; MTP có mã, chưa đo truyền trong lần này |
| Camera nội bộ | PARTIAL | `/dev/video0..2,32,33`, `/dev/media0..1`, 27 `v4l-subdev*`; dmesg `123 s` rear `imx586` (`0x586`, `0x34`) `Probe/ACQUIRE/START_DEV Success`; cảm biến trước (`0xd8`) chưa xác định, chưa có capture HAL musl |
| Vân tay | PARTIAL | QSEECOM `fpctzapp` TA loaded (dmesg `117 s`), `fpsensor=fpc`; `nova-fingerprint` (daemon, tên cũ `nova-fptouch`) enroll/verify/list/remove + DB, rung khi chạm; đã nối Cài đặt → Face ID & Mật mã + kho bảo mật; chờ ngón tay thật để nghiệm thu, chưa `/dev/fingerprint` |
| Modem / QMI | PARTIAL | `subsys.modem=ONLINE`, `qmi.smdcntl8=present`; chưa voice/SMS/data userspace |
| Cảm biến / xoay | BLOCKED | IIO chỉ 2 VADC PMIC; ADSP `sensor_pd` ONLINE nhưng không accel/gyro/prox/light |
| Đèn pin / flash / rung | VERIFIED | `led:torch_0|1` `100/900`, `led:flash_0|1` `900/1500`, `led:switch_0|1`, `vibrator` |
| Ngủ sâu | MISSING / chưa chạy | `kernel_low_power=off`, `power_states=freeze mem`, `ui_deep_sleep=0`, `suspend.success=0` |
| FM / GNSS | MISSING | Không có `/dev/radio*` hay `/dev/gnss*` |

**Cập nhật 2027-01-02 (chưa flash):** Đài FM đã có driver `qca-fm` (V4L2
`/dev/radio0`, FM-HCI trên UART BT mux trong `hci_qca`) + tiền nạp
`qca-fwload` + `fmctl`, build trong `out/boot-novalinux-fm.img` (sha256
`377b29bc…`), chờ xác nhận flash; bảng trên vẫn là số đo trên boot
`4e06d4cb…` đang chạy (chưa có `/dev/radio0`). GNSS vẫn MISSING. Chi tiết:
[fm-radio.md](fm-radio.md).

