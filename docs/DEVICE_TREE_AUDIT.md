# DEVICE TREE AUDIT — violet (SM6150)

Ngày: 2026-12-16. Nguồn: kernel tree thật
`/root/lineageos-src/kernel/xiaomi/sm6150/arch/arm64/boot/dts/qcom/`.
Repo LinuxViolet **không chứa DTS** — DTB được build cùng kernel (xem
`build/build_kernel.sh`), nên mọi thay đổi DT phải đi kèm rebuild kernel và
giữ nguyên boot image cũ để quay lại.

## 1. Cây include

```
violet-sm6150.dts
├── sm6150.dtsi                 (SoC: CPU, USB, Bluetooth WCN3990, SLIMbus, ...)
├── sm6150-idp.dtsi             (board IDP + sm6150-camera-sensor-idp.dtsi)
├── sm6150-audio-overlay.dtsi
└── xiaomi/violet/violet-sm6150.dtsi
    ├── violet-sm6150-audio.dtsi
    ├── violet-sm6150-battery.dtsi
    ├── violet-sm6150-camera.dtsi
    ├── violet-sm6150-display.dtsi
    ├── violet-sm6150-fingerprint.dtsi
    ├── violet-sm6150-ir.dtsi
    ├── violet-sm6150-memory.dtsi
    ├── violet-sm6150-pinctrl.dtsi
    ├── violet-sm6150-pm6150.dtsi
    ├── violet-sm6150-pm6150l.dtsi
    ├── violet-sm6150-regulator.dtsi
    ├── violet-sm6150-thermal.dtsi
    ├── violet-sm6150-touchscreen.dtsi
    └── violet-sm6150-usb.dtsi
```

`violet-sm6150-overlay.dts` là bản overlay (DTBO) cùng nội dung cho
`qcom,msm-id = <355 0x0>` và `board-id = <34 0>`.

## 2. Thành phần DT đã xác nhận (đọc từ DTS)

| Nhóm | Node / compatible | Ghi chú |
|---|---|---|
| Display | nhiều panel DTSI: `dsi-panel-nt36672a-shenchao-fhd-video.dtsi`, `dsi-panel-ft8719-tianma-fhd-video.dtsi`, ... | Kernel chọn panel qua cmdline: `dsi_nt36672a_shenchao_vid_display` (máy audit dùng NT36672A Shenchao) |
| Touch | `sm6150-novatek-i2c_f7b.dtsi` + `sm6150-ft8719-i2c_f7b.dtsi`, compatible `novatek,NVT-ts`, `focaltech,fts`, `novatek-mp-criteria-5915/5916` | Cả hai controller được khai báo; runtime bind **NVT** (`NVTCapacitiveTouchScreen`, event1) |
| Camera | `qcom,actuator@0/1`, `qcom,eeprom@0/1`, `qcom,cam-sensor@0/1/2`, `qcom,camera-flash` | Sensor model không nằm trong DT (driver generic `qcom,cam-sensor`); userspace CamX chọn sensor. CCI GPIO 17–20 |
| Audio | `wcd937x_codec`, `ti,tas2563` @ I2C 0x4c, `qcom,msm-dai-tdm-tert-rx`, MI2S0/1/2, `qcom,msm-cdc-pinctrl` | Loa ngoài là TAS2563 trên MI2S; card IDP vẫn khai báo WSA (không có trên violet) |
| Fingerprint | `goodix,fingerprint` và `fpc,fpc1020` cùng khai báo; supplies `pm6150l_l7`/`pm6150l_l10` | cmdline `androidboot.fpsensor=fpc` → phần cứng dùng **FPC1020** |
| IR | `&qupv3_se6_spi` → `qcom,spi-msm-codec-slave` | IR blaster qua SPI; chưa có node consumer/lirc ở runtime |
| Battery | 3 file pin: ATL, Coslight, Sunwoda `LC_M6300_*_FG.dtsi` | 4000 mAh; QG đọc SDAM |
| Thermals | `violet-sm6150-thermal.dtsi` | Nhiều zone CPU/GPU/modem/WLAN/display |
| USB | `violet-sm6150-usb.dtsi` | DWC3 dual-role + extcon |
| Regulators | `violet-sm6150-regulator.dtsi`, `pm6150/pm6150l` | Wi-Fi/BT/audio/camera dùng chung PM6150L rails |
| Memory | `violet-sm6150-memory.dtsi` | `wlan_msa_mem` ... |
| RTC | `qcom,qpnp-rtc` (PM6150) | runtime `/dev/rtc0`, since_epoch ~1970 |

## 3. Khoảng trống DT đã xác minh

| # | Vấn đề | Bằng chứng | Ảnh hưởng |
|---|---|---|---|
| DT-1 | Node Bluetooth `qca,wcn3990` có `qca,bt-vdd-core/pa/ldo-supply` nhưng **không có GPIO reset/enable** (`qca,bt-reset-gpio`, sw-ctrl) | `sm6150.dtsi` dòng 1796–1808 | `hci0` xuất hiện nhưng `qca_setup`/firmware download không hoàn tất → BT BLOCKED |
| DT-2 | Không có node cảm biến (accel/gyro/prox/light/magn) | grep toàn bộ `xiaomi/violet/*.dtsi`: không có `compatible` cảm biến | Sensors MISSING dù `CONFIG_SENSORS_SSC=y` |
| DT-3 | Không có GNSS node | không có `gnss`/`qcom,gnss` trong DT violet | GNSS MISSING |
| DT-3b | Không có NFC node | không có `nq`/`nfc` trong DT violet; `CONFIG_NFC` không bật | NFC UNKNOWN/UNSUPPORTED |
| DT-4 | Card audio dùng cấu hình IDP (WSA speaker) thay vì TAS2563 violet | `violet-sm6150-audio.dtsi` có `tas2563@4c` nhưng card không include vào `qcom,codec-aux-devs` | Loa ngoài BLOCKED dù amp probe OK |
| DT-5 | Camera sensor model không mô tả trong DT | `qcom,cam-sensor` generic | Không thể biết sensor từ DT; phải qua userspace HAL |
| DT-6 | Panel/touch có nhiều biến thể khai báo cùng lúc | 2 DSI panel, 2 touch controller | Kernel chọn bằng cmdline/boot; tài liệu phải ghi rõ biến thể đang dùng |
| DT-7 | Không có node watchdog cho userspace | không thấy `/dev/watchdog` trên máy | Không thể feed WDT từ daemon |

## 4. Đề xuất sửa Device Tree (theo ưu tiên)

| Ưu tiên | Thay đổi | Bằng chứng/nguồn | Rủi ro | Cách nghiệm thu |
|---|---|---|---|---|
| P0 | Thêm GPIO reset/enable cho BT WCN3990 (đúng chân theo schematic violet; cần xác minh từ LineageOS DT hoặc vendor) | DT hiện thiếu; docs/bluetooth.md ghi nhận; kernel mainline `hci_qca` cần reset | Trung bình: sai GPIO có thể reset nhầm PMIC | `btattach` log thấy `qca_setup` xong, `hci0` có BD_ADDR, `bluetoothctl show` có controller |
| P1 | Đưa TAS2563 vào machine driver/`codec-aux-devs` hoặc tạo dai-link riêng cho MI2S | `tas2563@4c` probe OK; card IDP bỏ qua nó | Thấp–trung bình: có thể vỡ route tai nghe đang chạy | `tinymix` có control loa; phát tone nghe được ở loa; tai nghe vẫn chạy |
| P2 | Thêm node watchdog hoặc bật driver watchdog có sẵn | dmesg có `wdog_bark_irq_handler` | Thấp | `/dev/watchdog` xuất hiện; daemon feed thử |
| P3 | Thêm node IR consumer (rc-core/lirc) | `spi0` + `qcom,spi-msm-codec-slave` có | Thấp | `/sys/class/rc` hoặc `/dev/lirc*` |
| P4 | Khai báo cảm biến nếu xác định được IC (cần teardown/log LineageOS) | hiện không có bằng chứng IC | Cao nếu đoán sai | IIO device tương ứng xuất hiện + đọc được mẫu |
| P5 | GNSS: bật `CONFIG_GNSS` + node nếu modem GNSS dùng được | `.config` hiện `# CONFIG_GNSS is not set` | Trung bình | `/dev/gnss0` + NMEA |
| P6 | Camera: chỉ sửa DT khi có kế hoạch V4L2/ISP thật | capture chưa từng chạy | Cao (treo kernel) | `camctl capture` trả frame RAW10 hợp lệ |

**Quy tắc:** không sửa DTB trên máy; sửa DTS trong kernel tree → rebuild →
flash boot (có SHA-256 + đọc lại) → giữ `boot-novalinux.prev.img` để rollback.

## 5. Ghi chú đối chiếu

- `docs/bluetooth.md` từng ghi “DT thiếu regulator”; kiểm tra mã nguồn cho
  thấy regulator **đã có** trong `sm6150.dtsi`, thiếu là **GPIO reset/enable**.
  Tài liệu này là bản đính chính.
- Runtime touch là NVT dù DT include cả FT8719; `HARDWARE_COMPATIBILITY.md`
  trước đây ghi “NVT” là đúng, nhưng cần nêu rõ driver FT8719 không dùng.
