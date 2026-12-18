# HARDWARE AUDIT — NovaLinux (violet)

Ngày audit: **2026-12-16** (cập nhật 2026-12-18: loa TAS2563 và micro WCD937x
đã kiểm chứng qua ứng dụng giọng nói Nova AI). Thiết bị: Xiaomi Redmi Note 7 Pro (`violet`),
SM6150 / Snapdragon 675, Adreno 612, AMOLED 1080×2340.
Kernel đang chạy khi đo: `4.14.357-openela-perf-ge03e5ba22586-dirty #8
SMP PREEMPT aarch64`, boot image `18017c7394c6c85049b32340eb93d85148dcab3db2a163e9a5b12ff2bcd6100e`
(đã flash + đọc lại VERIFIED trong ngày).

Báo cáo này là bản kiểm toán đầy đủ. Các file cùng bộ được cập nhật thay vì
nhân bản: `HARDWARE_COMPATIBILITY.md` (bảng trạng thái), `DRIVER_STATUS.md`
(chi tiết driver), `FIRMWARE_INVENTORY.md` (firmware), `DEVELOPMENT_ROADMAP.md`
(lộ trình). File mới: `KERNEL_DRIVER_MATRIX.md`, `DEVICE_TREE_AUDIT.md`,
`HARDWARE_DIAGNOSTICS.md`, `DRIVER_PORTING_GUIDE.md`,
`FIRMWARE_SOURCE_INDEX.md`, `HARDWARE_TEST_PLAN.md`.

## 1. Phương pháp và mức bằng chứng

Nguồn dữ liệu (không suy đoán):

1. Kernel tree thật trong WSL: `/root/lineageos-src/kernel/xiaomi/sm6150`
   (LineageOS, `4.14.357-openela`), cấu hình build đầy đủ
   `/root/build/violet-kernel/.config` và Device Tree
   `arch/arm64/boot/dts/qcom/xiaomi/violet/*.dtsi`.
2. Chạy trên máy thật qua SSH (chỉ lệnh đọc): `/proc`, `/sys`, `dmesg`,
   `lsblk`, `/proc/asound`, `/dev/*`.
3. Mã nguồn trong repo: `build/`, `rootfs-overlay/`, `tools/`, `docs/`.
4. Tìm nguồn Internet ở PHASE C (ghi trong `FIRMWARE_SOURCE_INDEX.md`).

Mỗi mục được phân loại theo **chuỗi bằng chứng** (không được nhảy cóc):

| Mức | Ý nghĩa |
|---|---|
| E1 | Driver có trong kernel source |
| E2 | Đã bật trong `.config` (`=y`/`=m`) |
| E3 | Đã biên dịch vào ảnh kernel (built-in hoặc module có trong initramfs) |
| E4 | Đã load / khởi tạo lúc boot |
| E5 | Thiết bị đã probe (node/sysfs/subdev xuất hiện) |
| E6 | Firmware đã được nạp thành công |
| E7 | Phần cứng hoạt động (có dữ liệu/âu thanh/hình ảnh thật) |
| E8 | Tính năng đã được kiểm thử thực tế trên máy |

Nhãn trạng thái: `VERIFIED` (E7–E8), `PARTIAL` (E5–E6, thiếu chức năng),
`IMPLEMENTED` (có mã, chưa có bằng chứng chạy), `MISSING` (không có thành phần),
`BLOCKED` (có mã nhưng bị chặn), `UNKNOWN` (chưa đủ bằng chứng),
`UNSUPPORTED` (kiến trúc hiện tại không thể dùng).

## 2. Bảng kiểm kê phần cứng

### A/B. SoC, CPU, GPU

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| Snapdragon 675 (SM6150), 8× ARM64 | `CONFIG_ARCH_QCOM`, cpufreq/cpuidle/thermal (vendor) | — | `nova-hw cpu` | VERIFIED | 2 policy cpufreq (`policy0`: CPU0–5, `policy6`: CPU6–7), governor `schedutil`; `/proc/cpuinfo` 8 CPU |
| RPMh/RPM, regulators, clocks | `CONFIG_QTI_RPMH_API`, `CONFIG_REGULATOR_RPMH`, `CONFIG_COMMON_CLK_QCOM` | — | nova-hw đọc | VERIFIED | DT/sysfs regulator đọc được; charger/codec dùng chung |
| Adreno 612 (GPU) | `CONFIG_QCOM_KGSL`, devfreq `msm-adreno-tz` | — | **không có** Mesa/GLES/Vulkan trong rootfs | PARTIAL | E5: `kgsl-3d0` = `Adreno612v1`, 290 MHz, 0% busy. `libEGL/libGLESv2/gbm` chỉ có trong `/opt/chromeroot`, không có DRI driver/ICD trong rootfs OS → UI vẫn vẽ CPU |
| GPU thermal/devfreq | `CONFIG_DEVFREQ_GOV_QCOM_ADRENO_TZ` | — | nova-hw `gpu` | VERIFIED | governor/max_freq đổi được; chưa có workload GPU thật |

### C. Display và touchscreen

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| AMOLED 1080×2340 (panel NT36672A Shenchao) | `CONFIG_DRM_MSM` + `CONFIG_DRM_MSM_DSI_STAGING` | panel DTS | shell qua DRM dumb buffer | VERIFIED | cmdline `msm_drm.dsi_display0=dsi_nt36672a_shenchao_vid_display`; log `drm: conn=28 crtc=108 mode=1080x2340x60`; flip ok |
| Backlight | WLED/panel driver | — | sysfs | VERIFIED | `/sys/class/backlight/panel0-backlight/brightness` 0–4095 (audit đọc 0 khi màn hình tắt; trước đó 4095) |
| Touchscreen | `CONFIG_TOUCHSCREEN_NVT_F7B` (driver NVT thực tế bind) | touch firmware trong driver | evdev | VERIFIED | `/dev/input/event1`, tên `NVTCapacitiveTouchScreen`; multi-touch/gesture do shell đọc. `TOUCHSCREEN_FTS_F7B` (FT8719) cũng built nhưng **không** phải controller đang dùng |
| Xoay màn hình | software rotation trong nova-ui | — | Control Center | VERIFIED | `nv_set_rotation` + `/opt/state/rotation`; xoay phần mềm vào scanout buffer |
| Suspend/resume display | DRM runtime PM | — | shell | PARTIAL | Đường suspend mới được triển khai; cần test `Ngủ` từ menu nguồn |

### D. Wi-Fi

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| WCN3990 WLAN | `CONFIG_QCA_CLD_WLAN`, `CONFIG_ICNSS`, `CONFIG_ICNSS_QMI` | `wlanmdsp.mbn`, `bdwlan.bin/b0b…b38`, `WCNSS_qcom_cfg.ini` | `wifi-up.sh`, `wlfwprobe`, `wpa_supplicant`, `wpa_cli` | VERIFIED | `wlan0` UP `192.168.0.7/24`, SSID `TOTOLINK_A720R`, WPA2, RSSI −35…−47 dBm; DHCP xong ~85 s sau boot khi WCSS lên bình thường |
| Wi-Fi 5 GHz / hotspot / Wi-Fi Direct | cùng driver | cùng firmware | `hostapd` chưa có | PARTIAL | wlan0 2.4 GHz đã nối; 5 GHz/hotspot/P2P chưa test (`p2p0` tồn tại, DOWN) |
| Wi-Fi suspend/auto-reconnect | qcacld PMO | — | wpa_supplicant | PARTIAL | WoW được bật khi suspend; chưa soak reconnect nhiều lần |
| Data path IPA offload | `CONFIG_IPA3`, `CONFIG_IPA_WDI_UNIFIED_API` | `ipa_fws` | — | PARTIAL | Khi nối lại mạng: `ol_txrx_ipa_setup_iface: ipa_wdi_reg_intf failed: ret=-14`, `fail to alloc DMA buff` → IPA offload lỗi; lưu lượng vẫn qua đường phần mềm. Cần theo dõi |
| WCSS bring-up độ tin cậy | icnss/qcacld | `wlanmdsp.mbn` | `wifi-up.sh` | PARTIAL | Có lần boot không thấy WLFW svc 69 (`wlfw port: none`, `echo ON > /dev/wlan` = Invalid argument) → Wi-Fi không lên sau 477 s. Chưa tìm ra nguyên nhân gốc |

### E. Bluetooth

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| WCN3990 Bluetooth (UART/QUP) | `CONFIG_BT_HCIUART_QCA`, `CONFIG_BT_QCA`, patch `kernel/qca-bt-init-speed.patch` | `crbtfw21.tlv`, `crnv21.bin` từ phân vùng p38 | `btattach`, `bluetoothd`, `bluealsad` | BLOCKED | `hci0` tồn tại (device → `ttyHS0`), rfkill không chặn, nhưng `bluetoothctl show` = `No default controller available`. Chip trả lời HCI_Reset/vendor command; `qca_setup` không hoàn tất. DT thiếu regulator `qca,bt-vdd-*` + reset GPIO |
| Bluetooth HID/A2DP/HFP | BlueZ + BlueALSA | — | `bluetoothd`, `bluealsad -p a2dp-source` | IMPLEMENTED | Daemon chạy; không thể kiểm chứng khi chưa có controller |

### F. Audio

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| ADSP (LPASS) | PIL qua `/sys/kernel/boot_adsp/boot` | `adsp.mdt` + 28 segment (từ stock dump; còn bản trên `/modem`) | `audio-probe` | PARTIAL | ADSP `ONLINE`, soundcard `sm6150idpsndcar` đăng ký; hai nguồn `adsp.mdt` khác hash chưa thống nhất |
| WCD937x codec | techpack audio (vendor), `sm6150-idp-snd-card` | ACDB | `audio-route`, `tinymix` | PARTIAL | Card 0 có; route tai nghe áp được; `cal_block is NULL` (ACDB chưa nạp) |
| Tai nghe (headphone playback) | WCD937x | — | `speaker-test -D hw:0,0`, Chromium | VERIFIED | PCM `state: RUNNING`, rc=0; đã nghe được trên máy ở phiên trước |
| Loa ngoài TAS2563 | `CONFIG_SND_SOC_TAS2563` (I2C `3-004c`, probe OK; aux codec card `sm6150idpsndcar`, DAI `PRI_MI2S_RX`) | `tas2563_uCDSP.bin` | `nova-audio-route speaker/voice`, `aplay -D hw:0,0` | VERIFIED | Cập nhật 2026-12-18: kcontrol `Configuration`, `Amp Output Level`, `Program`, `Calibration` + `PRIM_MI2S_RX Channels One / SampleRate KHZ_48 / Format S16_LE`; `PRI_MI2S_RX Audio Mixer MultiMedia1 On` + `Configuration 0` → nghe rõ TTS espeak-ng; loopback mic đo peak 8306/rms 386 |
| Microphone | WCD937x AMIC1 (TX CDC DMA, ADC0/DEC0) | ACDB | `nova-audio-route mic/voice`, `arecord -D hw:0,0` | VERIFIED | Cập nhật 2026-12-18: `TX DEC0 MUX SWR_MIC`, `TX SMIC MUX0 ADC0`, `ADC1_MIXER On`, `TX_CDC_DMA_TX_3 One`, `TX_AIF1_CAP Mixer DEC0`, `MultiMedia1 Mixer TX_CDC_DMA_TX_3`; `ADC1 Volume 8`, `TX_DEC0 Volume 84`; `arecord -f S16_LE -r 16000 -c 1` rms 489/peak 7594 khi loopback TTS; whisper base-q5_1 nhận dạng đúng câu lệnh tiếng Việt |
| A2DP | BlueALSA | — | `bluealsad` | IMPLEMENTED | Phụ thuộc Bluetooth đang BLOCKED |
| USB audio | `CONFIG_SND_USB_AUDIO_QMI` | — | — | PARTIAL | Kernel có; chưa test tai nghe USB |

### G. Camera

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| Camera nội bộ (chính IMX586, phụ S5K5E8, trước OV13855 theo docs/camera.md) | `CONFIG_SPECTRA_CAMERA`, `CONFIG_MSM_CAMCC_SM6150` | CamX sensor userspace blobs (Android) | `camctl` (native) | PARTIAL | E5: `/dev/video0` `cam-req-mgr`, `cam-isp`, 6 sensor subdev, actuator/flash/eeprom; chưa chạy `camctl capture` (có thể treo kernel), chưa có app. `nova-camera` chỉ UVC |
| Đèn flash camera | LED flash driver | — | sysfs | VERIFIED | `/sys/class/leds/led:flash_0|1`, `led:torch_0|1` điều khiển được qua nova-hw |
| Camera USB (UVC) | `CONFIG_USB_VIDEO_CLASS` | webcam | `nova-camera` | IMPLEMENTED | `/dev/video32/33` hiện là node camera nội bộ; chưa cắm webcam để test |

### H. Modem và telephony

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| Modem MPSS (Snapdragon X12) | `CONFIG_MSM_PIL`, GLINK/QRTR | `/modem/image/modem.mdt` + segment | `qrtr-ns`, `rmtfs`, `tqftpserv`, `pd-mapper` | PARTIAL | Modem PIL boot phục vụ Wi-Fi; `/dev/subsys_modem`, `/dev/smdcntl8`, `/dev/smd7/8/11` tồn tại |
| SIM/UIM | QRTR/QMI (modem) | modem | `tools/telephony/qmi_uim_probe.c` | PARTIAL | `UIM_GET_CARD_STATUS` result=0 error=0; layout card status chưa giải mã → chưa kết luận SIM ready |
| Thoại/SMS/data di động | QMI voice/WMS/DMS | modem | **không có** ModemManager/oFono/rild | MISSING | Chưa có dịch vụ; `CONFIG_RMNET_DATA` không bật; rmnet netdev chưa thấy |
| LTE/đăng ký mạng | modem | mcfg | — | MISSING | Chưa có stack |
| GNSS/GPS | `CONFIG_GNSS` **không bật** | modem GNSS engine | **không có** | MISSING | Chỉ có `ramdump_memshare_GPS`; không `/dev/gnss*` |

### I. Sensors

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| Accel/gyro/proximity/light/magnetometer | `CONFIG_SENSORS_SSC=y` (sensor core), chỉ IIO VADC PMIC probe | SLPI/sensor blob (Android) | **không có** | MISSING | `/sys/bus/iio/devices` chỉ có 2 VADC của PM6150/PM6150L; không có accel/gyro/prox/light; không có daemon |
| Sensor fusion / compass | — | — | — | MISSING | — |

### J. Power, battery, charging, suspend

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| Fuel gauge (QPNP QG) | vendor power_supply | SDAM/SOC | `nova-hw battery` | PARTIAL | `capacity=2%`, `status=Charging`, `batt_ma` −26…−36 khi đang sạc → gauge không đáng tin ở hai đầu dải; UI bù bằng OCV |
| Charger (SMB / PM6150) | `CONFIG_SMB1355_SLAVE_CHARGER`, smblib | — | sysfs | PARTIAL | Charging/USB online đọc được; chưa có policy giới hạn sạc |
| Thermal | nhiều `thermal_zone*` | — | nova-hw / `org.novalinux.flashlight` | VERIFIED | CPU/GPU/modem/WLAN/display đọc được; `nova-shell` poll derate đèn pin theo `pm6150l-tz`; chưa có daemon phản ứng chung |
| Suspend/resume (`mem`) | kernel PM + `lpm_levels.sleep_disabled=1` trong cmdline | — | menu nguồn `Ngủ` (UDC unbind → `mem` → rebind) | PARTIAL | Runtime: `suspend_stats/success=0`, `fail=10`, `last_failed_dev=a600000.ssusb`, `last_failed_errno=-16`, `last_failed_step=suspend`. Nguyên nhân gốc tìm thấy: lệnh unbind UDC ghi **0 byte** (no-op); đã sửa thành ghi `"\n"` + kiểm tra UDC rỗng trước khi `mem` trong `nova-shell-vq.c` (chưa flash). Đọc `/sys/power/wakeup_count` có thể block trên kernel này → script audit dùng timeout từng lần đọc |
| Tắt/khởi động lại | PMIC PON | — | menu nguồn | VERIFIED | Menu 5 mục; phím nguồn ngắn tắt/mở màn hình, giữ ≥2 s mở menu |

### K. USB, storage, khác

| Phần cứng | Driver/kernel | Firmware | Userspace | Trạng thái | Bằng chứng / blocker |
|---|---|---|---|---|---|
| USB gadget (MTP/PTP/RNDIS/ACM) | `CONFIG_USB_CONFIGFS_*`, `CONFIG_USB_DWC3_DUAL_ROLE` | — | `usb-mode`, `mtp-responder` | VERIFIED | MTP được Windows nhận (“NovaLinux violet”, “Bộ nhớ trong”); đo ~35–40 MB/s, hash khớp; RNDIS + SSH; ACM `ttyGS0` |
| USB host/OTG | DWC3 + extcon | — | — | PARTIAL | Dual-role có trong kernel; role switch chưa đo; webcam UVC cần OTG |
| eMMC | `CONFIG_MMC_SDHCI_MSM` | — | — | VERIFIED | `mmcblk0` 116 GB; `/opt` p87 ext4 106.5 GB rw |
| microSD | `CONFIG_MMC_SDHCI_MSM` | — | init watcher exFAT/VFAT | PARTIAL | `mmc1` host + LED tồn tại; chưa có thẻ để test (`mmcblk1` chưa xuất hiện) |
| Vibration | `CONFIG_LEDS_QPNP_VIBRATOR_LDO` | — | nova-hw / shell | VERIFIED | `/sys/class/leds/vibrator/{duration,activate}`, max 100 ms/đơn vị |
| Flashlight/IR LED? | `CONFIG_LEDS_QPNP_FLASH_V2`, WLED | — | nova-hw / `org.novalinux.flashlight` / Control Center + màn hình khóa | VERIFIED | `led:torch_0|1` 0–900, `led:flash_0|1` 0–1500; kernel chỉ stage dòng nên phải bật `led:switch_0|1` mới sáng thực (điện áp pin tụt ~34 mV); thư viện port `drv-power::flashlight` (3-bit level, loại trừ torch/flash, derate `pm6150l-tz` 1000/500/200 mA tại 60/80 °C, fault OPEN/SHORT/DROOP) |
| Fingerprint FPC1020 | `CONFIG_FINGERPRINT_FPC1020`, `CONFIG_INPUT_FINGERPRINT` | — | **không có** HAL | PARTIAL | DT khai báo cả Goodix và FPC; cmdline `androidboot.fpsensor=fpc` → phần cứng FPC; `/sys/bus/platform/drivers/fpc1020` có nhưng không `/dev/fpc1020`, chưa có daemon/UI mở khoá |
| NFC | `CONFIG_NFC_NQ=y` nhưng `CONFIG_NFC` không bật | — | — | UNKNOWN/UNSUPPORTED | Không có node `/dev/nfc*`; mô hình violet không được chứng minh có NFC |
| IR blaster | `CONFIG_...spi-msm-codec-slave` trong DT | — | — | PARTIAL | `spi0` master có; không thấy `/dev/lirc*` / `/sys/class/rc` |
| RTC | `qpnp-rtc` | — | — | PARTIAL | `/dev/rtc0`, tên `qcom,qpnp-rtc`, `since_epoch=36141` → RTC chạy từ 1970; cần NTP (`time-sync`) mỗi lần boot |
| Watchdog | PMIC charger WDT | — | — | PARTIAL | `wdog_bark_irq_handler` xuất hiện trong dmesg; không có `/dev/watchdog` cho userspace |
| Secure boot | bootloader | — | — | PARTIAL | `androidboot.verifiedbootstate=orange`, `secureboot=1`; thiết bị đã unlock |

## 3. Tổng hợp

Đếm chính xác theo **50 dòng** trong các bảng §2 (một dòng có thể là một
tính năng của cùng subsystem):

| Trạng thái | Số dòng | Gồm |
|---|---|---|
| VERIFIED | 18 | CPU, RPMh/regulator, GPU thermal, display, backlight, touch, xoay, Wi-Fi core, tai nghe, loa ngoài TAS2563, micro WCD937x, flash camera, thermal, tắt/khởi động lại, USB gadget, eMMC, rung, đèn pin |
| PARTIAL | 22 | GPU, suspend display, Wi-Fi 5 GHz, Wi-Fi suspend, IPA, WCSS, ADSP, codec, USB audio, camera nội bộ, modem, SIM, fuel gauge, charger, suspend, USB host, microSD, fingerprint, IR, RTC, watchdog, secure boot |
| IMPLEMENTED | 3 | A2DP qua BT (2 dòng: HID/A2DP và audio), UVC camera |
| MISSING | 5 | Voice/SMS/data, LTE/registration, GNSS, sensors, sensor fusion |
| BLOCKED | 1 | Bluetooth controller |
| UNKNOWN | 0 | — |
| UNKNOWN/UNSUPPORTED | 1 | NFC |

Tổng = 18 + 22 + 3 + 5 + 1 + 0 + 1 = **50**. Bảng chi tiết ở trên là nguồn sự
thật; con số này thay đổi khi có phép đo mới (xem `HARDWARE_TEST_PLAN.md`).

## 4. Khoảng trống theo loại (Gap Analysis)

- **Missing driver (kernel):** GNSS (`CONFIG_GNSS` không bật), NFC (core không bật),
  sensor cảm biến (chỉ có SSC core, thiếu driver/userspace).
- **Missing firmware:** chưa có firmware WLAN 5 GHz riêng? (dùng cùng bdwlan), BT
  TLV coi như có nhưng chưa nạp thành công; ACDB audio calibration cho violet;
  GNSS engine.
- **Driver requires porting:** Bluetooth WCN3990 TLV/baud/reset (CAF 4.14 →
  mainline `btqca` logic), modem data (`RMNET_DATA`). (TAS2563 + WCD937x audio
  không còn là khoảng trống: amp đã là aux codec của card, mixer route được
  bằng `tinymix` — xem `docs/audio.md`.)
- **Driver requires kernel patch:** BT regulator/reset GPIO trong DT; camera
  CSID/VFE/TZ path nếu muốn capture; IPA WDI partial header allocation.
- **Missing Device Tree configuration:** `qca,bt-vdd-*`/reset GPIO; sensor nodes.
- **Missing userspace HAL:** fingerprint, sensors, camera capture app, telephony
  (ModemManager/oFono), GNSS, power daemon, firmware manager.
- **Missing system service:** service manager, IPC bus, firmware loader, OTA.
- **Hardware unsupported:** camera nội bộ trên musl hiện tại nếu không có HAL;
  NFC nếu phần cứng không có.
- **Runtime failure:** IPA WDI `ret=-14`; BT `qca_setup`; WCSS bring-up chập chờn.
- **Requires physical verification:** webcam UVC, thẻ microSD, SIM, tai nghe BT,
  suspend/resume, OTG, fingerprint. (loa ngoài + mic đã đo xong 2026-12-18.)

## 5. Những việc cần người dùng có thiết bị thực hiện

1. Cắm webcam USB-C OTG → `nova-camera` preview/chụp.
2. Cắm thẻ microSD → kiểm tra mount `/mnt/sdcard`.
3. Cắm SIM → chạy `qmi_uim_probe` (khi có binary) để giải mã card status.
4. Bấm `Ngủ` trong menu nguồn → xem có vào deep sleep và đánh thức được không.
5. ~~Nghe thử loa ngoài (nếu có route) và ghi âm mic để xác định UNKNOWN.~~
   Đã làm 2026-12-18: loa TAS2563 phát được và mic WCD937x ghi được (xem
   `docs/audio.md` § Cập nhật 2026-12-18, `docs/nova-ai.md` § Giọng nói).
6. Bật Bluetooth: báo đèn/chip có sống nhưng chưa có controller; cần log serial.

## 6. Kết luận

NovaLinux đã khai thác **tốt** nhóm phần cứng cốt lõi để làm hệ điều hành
di động thật: display, touch, CPU, lưu trữ, USB gadget/MTP, Wi-Fi, audio tai
nghe, flash, rung, thermal, power-key. Phần còn thiếu tập trung ở nhóm
**kết nối và cảm biến** (BT, sensor), camera nội bộ, **modem/telephony/GNSS**
và **userspace HAL** tương ứng (loa ngoài + mic đã hoạt động từ 2026-12-18). Không có
mục nào được đánh VERIFIED chỉ vì “có node”.

Lộ trình chi tiết: `DEVELOPMENT_ROADMAP.md` § Hardware roadmap.
Kế hoạch kiểm thử: `HARDWARE_TEST_PLAN.md`. Script chẩn đoán:
`HARDWARE_DIAGNOSTICS.md` và `tools/diagnostics/`.
