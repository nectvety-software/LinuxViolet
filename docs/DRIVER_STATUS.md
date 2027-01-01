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
| BT HCI UART QCA | `CONFIG_BT_HCIUART=y`, `SERDEV`, `QCA`, `BT_HIDP`, `UHID` + patch `btqca.c` WCN3990 | `/dev/ttyHS0`, `crbtfw21.tlv`, `crnv21.bin` | VERIFIED | `QCA setup on UART is completed`, `hci0` powered, quét LE 6–14 thiết bị; xem `docs/bluetooth.md` §7 |
| BT patch baud | — | `kernel/qca-bt-init-speed.patch`, `tools/bt/btattach.c` | VERIFIED | `init_speed = 0`; `reset_cmd_ok()` thử `HCI_Reset` ở 115200 và 3 Mbaud, attach xong `proto QCA` |
| BlueZ | userspace | dbus + bluetoothd | VERIFIED | `bluetoothctl show` → `Controller 02:A9:B9:2A:EF:DC`, `Name: BlueZ 5.88` |
| BlueALSA A2DP | userspace | bluealsad | IMPLEMENTED | Chạy nền; cần một tai nghe đã ghép đôi để kiểm chứng |
| FM radio WCN3990 (`qca-fm`) | `CONFIG_RADIO_QCA_FM=y` (`kernel/novalinux.config`, `kernel/fm/`) | FM-HCI trên `/dev/ttyHS0` (mux trong `hci_qca`), `qca-fwload` + `crbtfw21.tlv` patch 0x0002 + `crnv21.bin` (BT+FM NVM) | BUILT — chưa flash | Driver `/dev/radio0` + `fmctl` + `qca-fwload` đã build trong `out/boot-novalinux-fm.img` (sha256 `377b29bc…`); máy đang chạy boot `4e06d4cb…` chưa có `/dev/radio0`. Probe userspace đã kiểm chứng chuỗi FM-HCI (ENABLE_SLIMBUS→ENABLE_RECV→SET_RECV_CONF→TUNE, TUNE_STATUS 87500 kHz rssi=-115 serv=0) và `qca-fwload` (patch 0x1→0x2 + NVM 20 đoạn); audio SLIMbus chưa nối; xem `docs/fm-radio.md` |
| Techpack audio (ADSP/Bolero/WCD937x/TAS2563) | vendor defconfig (built-in) | `adsp.*`, ACDB | PARTIAL | Card 0 `sm6150idpsndcar` đăng ký sau khi nạp ADSP; route tai nghe WCD937x chạy (PCM `RUNNING`); còn ACDB cal + route loa TAS2563 |
| Camera CamX/Spectra | vendor defconfig | CamX HAL Android | BLOCKED | Không chạy trên musl; chỉ còn node cam-req-mgr/cam_sync |
| UVC | `CONFIG_MEDIA_USB_SUPPORT=y`, `CONFIG_USB_VIDEO_CLASS=y` | webcam USB | IMPLEMENTED | App V4L2 có; chưa cắm webcam |
| KGSL (Adreno 612) | vendor defconfig | `/dev/kgsl-3d0` | PARTIAL | Node + thermal + devfreq governor/freq; không có userspace GLES |
| IIO | — | PMIC VADC | PARTIAL | Chỉ có vadc; không accel/gyro/prox/light |
| power_supply (battery/charger) | vendor defconfig | qpnp QG | PARTIAL | capacity/status/voltage/temp/health; QG coi SOC SDAM lúc tắt máy là đúng trong 360 s sau reboot và DT thiếu `qcom,ocv-timer-expiry-min`, nên reboot nhanh giữ SOC cũ (pin đầy vẫn báo 14%). UI dùng `nv_batt_capacity()` ước lượng OCV khi lệch ở hai đầu dải |
| QPNP vibrator LDO | vendor defconfig | `/sys/class/leds/vibrator` | VERIFIED | `duration` + `activate`; nova-hw `vibrate` |
| WLED torch/flash | vendor defconfig | `/sys/class/leds/led:torch_*`, `led:flash_*`, `led:switch_*` | VERIFIED | `org.novalinux.flashlight` (port `drv-power::flashlight`), nova-hw `torch`, Control Center + màn hình khóa; bật `led:switch_0|1` để LED sáng thực, derate nhiệt 1000/500/200 mA |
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
- **Đã chạy (31/12/2026)**: `qca_setup` hoàn tất (`QCA setup on UART is
  completed`), `hci0` powered, `btmgmt find` quét thấy thiết bị LE. Chi tiết
  `docs/bluetooth.md` §7.
- Chip giữ patch qua các lần boot: `Patch :0x00000001` → `QCA patch 0x1
  already loaded, skipping download`; nạp lại patch/NVM khi đã patch bị từ chối
  (`TLV with error stat 0x0 rtype 0x4 (0x5)`, `Failed to download NVM (-5)`).
- Vì NVM không nạp được, BD_ADDR do `rootfs-overlay/init` sinh cố định ở
  `/opt/bluetooth/bdaddr` và gán bằng `btmgmt public-addr` mỗi boot
  (`02:A9:B9:2A:EF:DC`, ổn định qua 3 lần reboot).
- Còn lại: ghép đôi thật. Nokia225 (`20:A9:9B:8D:CA:F4`) trả HCI status `0x04`
  (Page Timeout) vì điện thoại không ở chế độ chờ ghép đôi.

### 2.2 Audio nội bộ

- Card `0 [sm6150idpsndcar]` đăng ký khi ADSP được nạp (init ghi
  `/sys/kernel/boot_adsp/boot = 1`; ADSP `ONLINE`). Trước đó ADSP kẹt
  `OFFLINING` và không có card.
- Route tai nghe WCD937x (`/usr/bin/audio-route`, chuỗi mixer của
  `mixer_paths_idp.xml`): `speaker-test -D hw:0,0` rc=0, PCM `state: RUNNING`;
  các app media/trình duyệt cũng mở được PCM này.
- Còn thiếu: ACDB calibration (`cal_block is NULL`) và route loa ngoài
  (DT IDP khai báo WSA, violet dùng TAS2563 trên MI2S). Xem `docs/audio.md` §3.
- Chưa được phép tuyên bố loa/mic hoạt động.

### 2.3 Camera

- Node `cam-req-mgr`, `cam_sync`, `sde_rotator` là phần CamX/SDE, không phải
  camera userspace dùng được.
- Không có HAL Android → camera trong máy không dùng được.
- Hướng khả thi: UVC (đã có app) hoặc tự viết pipeline V4L2/ISP (rất lớn).

### 2.4 GPU

- **Vulkan chạy được**: Turnip (Mesa) trên nền KGSL — `kgsl_vk_probe`
  `pixel_check=PASS`, 200 submit trung bình 0,718 ms (~1393 fps), `gpubusy`
  tăng; cần `a630_sqe.fw`, `a612_zap.*`, `a612_rgmu.bin` trong
  `/lib/firmware`.
- **GLES/EGL qua Mesa Zink trên Turnip-KGSL: ĐẠT (2027-01-01)** — gallium
  `freedreno` không khả thi (cần `drm/msm` GPU) nhưng không cần: Zink chạy được
  trên Turnip. `egl_info` → EGL 1.5, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno
  (TM) 612 (MESA_TURNIP))`, `GL_VERSION=OpenGL ES 3.2 Mesa 26.3.2`, FBO
  clear+readback đúng pixel; `VQG_BACKEND=gles gles_frame_test` →
  `blit_rc=0 bad_samples=0`; `VQG_BACKEND=gles vqg_gles_test` → 21–24 FPS
  (720×1560) so với 69 FPS của CPU. Lưu ý: gọi `gles_frame_test`/`vqg_gles_test`
  **không** đặt `VQG_BACKEND=gles` sẽ ra `backend=cpu blit_rc=-1` (fallback CPU,
  không phải lỗi EGL). Chỉ cần `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/
  freedreno_icd.aarch64.json` (init đã export).
- UI vẫn render CPU mặc định (đường GPU+`glReadPixels` chậm hơn); mọi tuyên bố
  "tăng tốc GPU" phải kèm phép đo FPS/CPU. Bật GPU cho VQE bằng
  `VQG_BACKEND=gles` (bản biên dịch `-DVQG_ENABLE_GLES`); `nova-ui` có hook
  `-DNOVA_UI_GLES`.
- Điều khiển được: `devfreq/governor` (`msm-adreno-tz`, `performance`,
  `simple_ondemand`, `powersave`) và `devfreq/max_freq` (845…290 MHz) qua
  `nova-hw gpu`. Audit đầy đủ: `docs/GPU_CPU_AUDIT_2026-12-31.md` (§6),
  `docs/GPU_ACCELERATION_AUDIT.md`, `docs/GPU_ACCELERATION_AARCH64.md`.

### 2.5 nova-hw (điều khiển phần cứng native)

`/usr/bin/nova-hw` (nguồn `tools/hw/nova-hw.c`) gom các giao diện sysfs thật:

- `status` — báo cáo tổng hợp (display, input, pin, CPU, GPU, thermal,
  storage, USB, radio, camera, NFC).
- `torch on|off|<0..900>` (gọi `org.novalinux.flashlight`: quy đổi brightness 3-bit, bật `led:switch_0/1`, derate nhiệt PM6150L), `vibrate [ms]`.
- `battery`, `thermal`.
- `cpu [governor G|max kHz|performance|balanced|powersave]`.
- `gpu [governor G|max MHz|performance|auto]`.
- `storage`, `usb`, `sleep [on|off|now]`, `display [brightness N|rotation R]`,
  `sensor`, `radio`.

nova-shell dùng trực tiếp các node tương tự: Control Center có Wi-Fi,
Bluetooth, đèn pin, xoay, giao diện, khóa, trợ lý, nguồn; Settings có độ sáng,
âm lượng, chế độ CPU (cân bằng/tiết kiệm/hiệu năng), rung, ngủ sâu; phím
POWER tắt/mở màn hình, phím VOLUME chỉnh âm lượng.

## Cập nhật 2026-12-16 (đối chiếu kernel tree + runtime)

- **Touch**: driver bind là NVT (`CONFIG_TOUCHSCREEN_NVT_F7B`,
  `NVTCapacitiveTouchScreen` trên event1), không phải FT8719 dù
  `CONFIG_TOUCHSCREEN_FTS_F7B=y` và DTS include cả hai.
- **Display**: panel runtime là NT36672A Shenchao (cmdline
  `dsi_nt36672a_shenchao_vid_display`); DTS có nhiều panel biến thể.
- **Audio**: `/proc/asound/cards` có card 0 `sm6150idpsndcar`; route tai nghe
  WCD937x đã phát được (PCM RUNNING). Loa TAS2563 probe OK nhưng chưa nối vào
  card; mic chưa đo.
- **Bluetooth**: DT base `sm6150.dtsi` đã có `qca,bt-vdd-core/pa/ldo-supply`
  (pm6150l_l1/l2/l10); thiếu **GPIO reset/enable**. Mã WCN3990 TLV/baud của
  mainline `btqca` không có trong nhánh CAF 4.14 (xác minh: LineageOS
  android_kernel_xiaomi_sm6150, `drivers/bluetooth/btqca.c` không có chuỗi
  WCN3990).
- **Wi-Fi**: wlan0 hoạt động; dmesg có `ipa_wdi_reg_intf failed ret=-14`
  (IPA offload) khi nối lại. WCSS có lúc không lên (cần serial log).
- **MTP**: đã đo thật ~35–40 MB/s, hash hai chiều khớp; `GetStorageInfo` 64-bit
  low-word-first (Windows hiển thị ~98 GB trống/106 GB).
- **Camera nội bộ**: node `cam-req-mgr`, `cam-isp`, sensor/actuator/flash/
  eeprom đủ; capture chưa chạy (xem `docs/camera.md`).
- **GPU**: kgsl hoạt động; Vulkan Turnip chạy được; OpenGL ES/EGL chạy qua Zink trên Turnip-KGSL (GLES 3.2, `VQG_BACKEND=gles`, đo 21–24 FPS ở 720×1560 so với 69 FPS CPU) → UI vẫn mặc định CPU.
- **Fingerprint**: DT khai báo FPC + Goodix, cmdline `fpsensor=fpc`; driver
  `fpc1020` chỉ lái nguồn/reset/IRQ (SPI nằm trong TrustZone, không có node
  `/dev/fpc1020`). `nova-fingerprint` (daemon độc quyền giữ TA, tên cũ
  `nova-fptouch`) nạp trustlet `fpctzapp` qua `/dev/qseecom`, kích hoạt phát
  hiện ngón tay → **chạm cảm biến → rung** (2027-01-01) và phục vụ
  enroll/verify/list/remove qua socket + DB `/opt/state/fingerprint/db.bin`;
  đã nối Cài đặt → Face ID & Mật mã, màn hình khoá, khoá ứng dụng và Kho bảo
  mật (`nova-vault`, mã hoá tệp/ảnh/video). Chờ chạm ngón tay thật để nghiệm
  thu enroll/verify (chưa flash). Xem `docs/fingerprint.md`.
- **Sensors**: chỉ 2 IIO VADC; SSC driver có nhưng không có cảm biến bind.
- **GNSS**: `# CONFIG_GNSS is not set`.
- **Pin/suspend**: gauge kẹt 2% khi sạc. Suspend thực tế **thất bại 10 lần**
  (`/sys/power/suspend_stats`: `fail=10`, `last_failed_dev=a600000.ssusb`,
  `last_failed_errno=-16`). Nguyên nhân: mã unbind UDC ghi 0 byte nên không
  có tác dụng; đã sửa trong `nova-shell-vq.c` (ghi `"\n"`, kiểm tra UDC rỗng
  trước khi ghi `mem`, rebind sau resume) — cần flash và test lại. Đọc
  `/sys/power/wakeup_count` có thể block; script diagnostics dùng timeout.

## Cập nhật 2026-12-31 (Bluetooth WCN3990)

- `hci0` lên được: `QCA setup on UART is completed`, `btmgmt info` →
  `addr 02:A9:B9:2A:EF:DC version 8 manufacturer 29`, `current settings:
  powered ssp br/edr le secure-conn`; `btmgmt find` quét 6–14 thiết bị LE.
- `btqca.c` bỏ cả patch lẫn NVM khi `qca_patch_ver != 0`; nạp lại patch/NVM
  nhận `TLV with error stat 0x0 rtype 0x4 (0x5)` / `Failed to download NVM (-5)`.
- BD_ADDR cố định ở `/opt/bluetooth/bdaddr`, áp mỗi boot bằng `btmgmt
  public-addr` (retry 5 lần, `sleep 1` sau `power off`).
- Pair: Nokia225 `20:A9:9B:8D:CA:F4` trả HCI `0x04` Page Timeout — điện thoại
  chưa vào chế độ chờ ghép đôi; chưa có thiết bị nào ghép thành công.

Báo cáo đầy đủ: `HARDWARE_AUDIT.md`.

### Tiến độ driver so với audit 2026-12-10

| Subsystem | 2026-12-10 | 2026-12-16 | Thay đổi chính |
|---|---|---|---|
| Display / Touch | VERIFIED | VERIFIED | Làm rõ panel **NT36672A Shenchao**, touch bind **NVT** (FT8719 không dùng) |
| Audio | BLOCKED | PARTIAL | Soundcard `sm6150idpsndcar` đã đăng ký; tai nghe WCD937x phát được; loa TAS2563/mic còn mở |
| USB MTP | IMPLEMENTED | VERIFIED | Windows nhận; ~35–40 MB/s; hash hai chiều khớp; storage size hiển thị đúng |
| Wi-Fi | VERIFIED | VERIFIED (có lỗi) | Kết nối WPA2 + DHCP; phát hiện IPA WDI `ret=-14` và WCSS chập chờn |
| Idle drain | ~1.12–1.19 A | ~0.27–0.38 A | Sửa btattach quay vô hạn + llama-server luôn bật |
| Suspend / Power | PARTIAL | PARTIAL | `fail=10`, `a600000.ssusb` −16; tìm ra unbind UDC ghi 0 byte, đã sửa (chưa flash) |
| Power menu | chưa có | VERIFIED (preview) | 5 mục đủ nhãn; sửa lỗi nền nút vẽ đè chữ |
| Bluetooth | BLOCKED | VERIFIED (pair còn mở) | `hci0` powered, quét LE OK, BD_ADDR cố định `02:A9:B9:2A:EF:DC`; còn thử ghép đôi thật |
| Camera nội bộ | BLOCKED | PARTIAL | Đủ node Spectra/sensor/actuator/flash/eeprom; capture chưa chạy |
| Camera UVC | IMPLEMENTED | IMPLEMENTED | Chưa có webcam để test |
| Sensors | MISSING | MISSING | Chỉ VADC; chưa có driver cảm biến bind |
| Modem / SIM | PARTIAL | PARTIAL | UIM GET_CARD_STATUS result=0; chưa có telephony userspace |
| GNSS | MISSING | MISSING | `CONFIG_GNSS` không bật; modem có QMI LOC tiềm năng |
| Fingerprint | PARTIAL | PARTIAL | Trustlet `fpctzapp` nạp qua `/dev/qseecom`; `nova-fingerprint` (daemon socket) enroll/verify/list/remove + DB, rung khi chạm; đã nối Face ID & Mật mã + Kho bảo mật; chờ nghiệm thu ngón tay thật |
| GPU userspace | PARTIAL | PARTIAL | kgsl chạy, Vulkan Turnip PASS; GLES/EGL qua Zink trên Turnip-KGSL (EGL 1.5, GLES 3.2, `VQG_BACKEND=gles` probe PASS) nhưng chậm hơn CPU → UI vẫn CPU |
| eMMC / USB gadget | VERIFIED | VERIFIED | Không đổi |

## 3. Quy tắc cập nhật driver

1. Không sửa kernel nếu chưa có log `dmesg` trước/sau.
2. Mọi patch phải nằm trong repo (`kernel/*.patch` + mô tả cách áp dụng).
3. Config mới phải thêm vào `kernel/novalinux.config` nếu áp dụng được từ
   fragment; nếu vendor defconfig đã bật thì ghi chú rõ.
4. Sau khi đổi driver: build kernel, build rootfs/boot, test trên máy, lưu
   boot image tốt trước đó.

## 4. Cầu nối userspace `tools/drives-rs` (2026-12-19)

- Vendor toàn bộ 19 crate `no_std` từ `D:\os-system\REDMI-NOTE-7-PRO\drives`
  vào `tools/drives-rs/crates/` (giữ nguyên nguồn + test), thêm crate `drv-os`
  cầu nối user-space. Linux kernel 4.14 tiếp tục sở hữu thanh ghi/IRQ/DMA;
  không có MMIO/SPMI ghi trực tiếp từ user-space.
- **HAL 27 feature:** `nova-drives hal` (hoặc `qeaf_drives_api()` C ABI) đối
  chiếu `drv-hal::violet_registry()` với `/dev`, `/sys`, `/proc` để báo
  `READY`/`DEGRADED`/`FAILED`/`DEFERRED` kèm driver + evidence; chỉ đọc.
- **Firmware:** parser ELF32/64, MDT split (`adsp.mdt` + `.b00..bNN`),
  WCN3990 `bdwlan.bin`, manifest 11 firmware violet; lệnh `nova-drives fw
  manifest|inspect|verify`; không nhúng blob.
- **Protocol/model:** NMEA 0183 (`drv-gnss`), SMS PDU GSM7/UCS2/UDH
  (`drv-telephony`), IR NEC/RC5/Samsung (`drv-ir`), QMI TLV (`drv-core`),
  battery OCV+coulomb (`drv-power`), JEITA/thermal SMB5, rotation policy
  (`drv-sensors`), cpufreq OPP/thermal (`drv-cpufreq`), đọc CID/CSD eMMC
  (`drv-storage`) từ sysfs.
- **Tích hợp:** `libnova_drives.a` + `include/nova_drives.h` cho C/C++/language
  runtime, `qeaf_drives_api()` tương thích `tools/qeaf/include/qeaf_drives_api.h`,
  CLI `nova-drives` (cài `/usr/bin/nova-drives` trong rootfs), `--json` và
  `serve` NDJSON cho dịch vụ phân tán; tài liệu `docs/drives.md`.
- **Kiểm thử:** 294 test workspace (280 upstream + 14 `drv-os`) pass;
  `tools/drives-rs/test-host.sh` → `FFI_SMOKE_PASS`, `DRIVES_OS_HOST_OK`;
  `bash build.sh` tạo binary aarch64 static musl 515.272 B + `libnova_drives.a` 25.613.692 B (rust-lld).

- **Sửa lỗi firmware/storage (2026-12-19):** `drv-fw::Elf::program_header_metadata`
  + `Mdt` xử lý split `.mdt` có `p_offset` ngoài file; verify thật
  `adsp.mdt`/`modem.mdt` → `ok:true, segments:28`; `Cid::from_words` giải mã
  MDT CID theo JEDEC/kernel (`10/2018` thay vì `5/1997`). Workspace test:
  **296 pass** (`test-host.sh` → `DRIVES_OS_HOST_OK`).
- **Flash + test thiết bị (2026-12-19 09:04 UTC+7):** boot 49.082.368 B sha
  `0733aa43…` + recovery 24.584.192 B sha `3c20cef9…` flash qua recovery
  `VERIFIED`, boot `violet-linux`; `/usr/bin/nova-drives` sha `6dbaf48a…`;
  `fw verify adsp.mdt/modem.mdt` ok 28 segment; GNSS/SMS/IR/QMI/charger/
  rotation/cpufreq/restart-reason/serve và Face ID selftest pass; HAL 27 feature
  phản ánh đúng trạng thái kernel (wifi/sensors/gps/fingerprint/fm-radio thiếu
  node, camera `no_camera_driver`, pin gauge kẹt 2%).

- **Audit & cập nhật driver/firmware (2026-12-19 11:17 UTC+7):** HAL 27 feature
  → 12 READY / 11 DEGRADED / 3 FAILED (sensors, gps, fm-radio) / 1 DEFERRED
  (infrared). Sửa probe wifi (`dev/wlan` bound → DEGRADED, sau đó wlan0 READY)
  và fingerprint (FPC1020 TEE driver bound → DEGRADED, chưa có TEE/HAL
  userspace). `/init` symlink toàn bộ firmware `/modem/image` vào
  `/lib/firmware` (chỉ file thiếu) và bật CDSP (`8300000.qcom,turing`: dmesg
  `Brought out of reset`, `cdsp.mdt` 9 segment verify OK); boot check báo đủ
  11 mục manifest, 5 mục vendor-only (`a612_zap/rgmu`, `a630_sqe`,
  `ipa_fws`, `CAMERA_ICP`) báo missing. Build/flash: boot `fadad6cb…`,
  recovery `40f1f97a…`, `nova-drives` 515.672 B sha `49987b94…`, flash
  `VERIFIED`, boot `violet-linux`, wifi lên READY sau ~86 s.
