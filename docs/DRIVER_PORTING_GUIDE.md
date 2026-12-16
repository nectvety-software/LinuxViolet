# DRIVER PORTING GUIDE — violet

Ngày: 2026-12-16. Hướng dẫn port từng driver còn thiếu, kèm cách xác minh
tương thích. Không mục nào được đánh VERIFIED trước khi có log trên đúng máy.

## 0. Cổng kiểm tra tương thích bắt buộc (trước mọi port)

| Hạng mục | Cách kiểm |
|---|---|
| SoC | SM6150/675, `CONFIG_MACH_XIAOMI_VIOLET=y` trong kernel hiện tại |
| Hardware revision | `androidboot.hwlevel=MP`, `hwversion=1.9.0` trong cmdline |
| Kernel version/API | 4.14.357-openela; so API driver đích với `include/linux/version.h` và các hàm bị đổi |
| Device Tree binding | Đối chiếu `Documentation/devicetree/bindings/...` của driver đích; kiểm GPIO/regulator/clock/IRQ |
| GPIO | `gpioinfo`/DT; không đoán chân — lấy từ schematic hoặc LineageOS DTS |
| Regulator | `regulator_summary`/DT pm6150[l] |
| Clock | `clock_summary`/DT |
| IRQ | `/proc/interrupts` |
| DMA / IOMMU | DT `iommus`, SMMU node |
| Memory map | reserved-memory trong DT |
| Firmware ABI | tên + hash firmware, driver kỳ vọng |
| Userspace ABI | ioctl/struct, thư viện musl vs glibc |
| Dependency | package, daemon, dbus |
| Phân loại | VERIFIED/HIGH/MEDIUM/LOW/UNKNOWN/INCOMPATIBLE |

## 1. Bluetooth WCN3990 (ưu tiên P0)

**Hiện trạng:** `hci0` tồn tại (`/sys/class/bluetooth/hci0/device → ttyHS0`),
rfkill không chặn, `bluetoothctl show` = `No default controller available`.
DT `qca,wcn3990` có 3 regulator (pm6150l_l1/l2/l10) nhưng thiếu GPIO
reset/enable. Kernel 4.14 CAF `btqca.c` không có code WCN3990 (chỉ ROME).

**Phân loại tương thích: HIGH** cho phần cứng (đúng chip WCN3990), **MEDIUM**
cho API (backport sang 4.14).

**Nguồn:** mainline `drivers/bluetooth/btqca.c`, `hci_qca.c`
(torvalds/linux), lịch sử https://lwn.net/Articles/761628, firmware tên
`qca/crbtfw21.tlv` + `qca/crnv21.bin` (theo driver/log LKML 2019).

**Các bước:**

1. So sánh `btqca.c` mainline (hàm `qca_read_soc_version`,
   `qca_send_patch_config_cmd`, `qca_download_firmware`,
   `qca_set_baudrate`) với nhánh CAF 4.14.
2. Backport TLV download + baudrate switch + reset sequence, giữ nguyên
   `hci_qca` của 4.14 (serdev đã có `CONFIG_BT_HCIUART_SERDEV=y`).
3. Bỏ `kernel/qca-bt-init-speed.patch` nếu logic mainline thay thế được; nếu
   giữ, ghi lý do.
4. Thêm GPIO reset/enable vào node BT trong DTS (chân phải xác minh từ
   LineageOS violet DTS hoặc schematic; không đoán).
5. Xác minh firmware trong `/lib/firmware/qca/` đúng là WCN3990
   (`crbtfw21.tlv` đang trùng hash `apbtfw11.tlv` → cần kiểm nguồn).
6. Test: `btattach -B /dev/ttyHS0 -S 3000000` (hoặc tốc độ đúng),
   `bluetoothctl show`, scan, ghép tai nghe A2DP, ghép chuột HID.

**Nghiệm thu:** controller có BD_ADDR, scan thấy thiết bị, A2DP phát âm thanh,
HID hoạt động; log `qca_setup` hoàn tất không lỗi TLV.

**Rủi ro:** sai GPIO có thể reset PMIC/chip khác; giữ serial console để cứu.

## 2. Audio: loa TAS2563 và micro (P1)

**Hiện trạng:** card 0 `sm6150idpsndcar` đăng ký; tai nghe WCD937x chạy
(PCM RUNNING). TAS2563 probe OK ở I2C `3-004c` nhưng không có widget/kcontrol
trong card; card IDP khai báo WSA (violet không có). Mic chưa đo.

**Phân loại: MEDIUM.** Codec WCD937x có driver mainline
(`sound/soc/codecs/wcd937x.c`), TAS2563 dùng driver mainline `tas2781`; nhưng
**không có machine driver SM6150 upstream** → phải port/viết.

**Các bước:**

1. Giữ route tai nghe làm baseline (đã chạy).
2. Thêm TAS2563 vào `codec-aux-devs`/dai-link MI2S của card (DTS) hoặc tạo dai
   link riêng; xác định đúng MI2S TX/RX từ `violet-sm6150-audio.dtsi`.
3. Kiểm `tinymix` có control loa; phát `speaker-test`/`tinyplay`; đo bằng tai.
4. Mic: chọn DMIC/AMIC route, ghi `tinycap`, kiểm mức tín hiệu.
5. ACDB: thử nạp `acdbdata` từ vendor violet cho calibration; nếu không, ghi
   rõ PCM vẫn chạy nhưng calibration thiếu.

**Nghiệm thu:** loa phát tone nghe được; mic ghi được; tai nghe không hồi quy.

## 3. Sensors (P2)

**Hiện trạng:** chỉ 2 IIO VADC PMIC. Kernel `CONFIG_SENSORS_SSC=y` nhưng không
có cảm biến bind. IC khả dĩ theo LineageOS device info: **ST LSM6DS3C**
(accel/gyro) và **Sensortek STK3X3X** (light/prox). Chưa có teardown xác nhận.

**Phân loại: MEDIUM** cho LSM6DS3C (mainline `st_lsm6dsx` hỗ trợ họ LSM6DS3),
**LOW** cho STK3X3X (`stk3310` không chắc cùng chip), **UNKNOWN** magnetometer.

**Các bước:**

1. Xác minh IC thật: đọc log LineageOS sensor HAL hoặc schematic; không đoán.
2. Bật `CONFIG_IIO_ST_LSM6DSX` (+ I2C/SPI), thêm node DTS với đúng bus/chân.
3. Đọc `/sys/bus/iio/devices/iio:deviceX/{name,in_accel_raw,...}`.
4. Nếu STK3X3X không tương thích `stk3310`, viết driver mới (L) hoặc bỏ qua.
5. Daemon `nova-sensors` (UNIX socket) cho shell xoay màn hình/auto-brightness.

**Nghiệm thu:** ít nhất accel + light đọc được mẫu thay đổi; xoay màn hình tự
động có công tắc tắt.

## 4. Camera nội bộ (P3, rủi ro cao)

**Hiện trạng:** node Spectra (`video0 cam-req-mgr`, `cam-isp`, 6 sensor
subdev, actuator/flash/eeprom). `camctl capture` đã viết nhưng **chưa chạy**;
có thể treo kernel. `nova-camera` chỉ UVC.

**Phân loại: MEDIUM cho RAW/RDI, LOW cho ISP/AF/AWB.** Mainline CAMSS SM6150
hỗ trợ RAW; pipeline đầy đủ cần ISP/3A (không có trên Linux native).

**Các bước:**

1. Chạy `camctl bringup 1 imx586` qua serial (không qua màn hình), theo dõi dmesg.
2. Nếu ổn, chạy `camctl capture 1 /opt/state/cap.raw 4000 3000`; kiểm RAW10
   hợp lệ (không phải toàn 0/đen).
3. Nếu ổn định, viết app xem RAW hoặc chuyển sang demosaic phần mềm.
4. Phương án thay thế: UVC camera (đã có app) hoặc mainline CAMSS raw.

**Nghiệm thu:** một frame RAW10 thật, không treo máy; hoặc quyết định có bằng
chứng “không hỗ trợ”.

## 5. GPU (P4)

**Phân loại: INCOMPATIBLE với kiến trúc hiện tại.** Mesa freedreno A612 cần
kernel `drm/msm` ABI hiện đại; NovaLinux đang dùng Qualcomm kgsl 4.14 downstream.
Không có driver Mesa cho kgsl. Giữ CPU rendering; nếu sau này nâng kernel
mainline thì đánh giá lại. Không được tuyên bố “GPU acceleration” khi chưa có
phép đo FPS.

## 6. Modem / telephony / GNSS (P5)

**Hiện trạng:** modem PIL boot; `/dev/smdcntl8`, `smd7/8/11`; UIM probe
result=0. Không có ModemManager/oFono/qmicli; `CONFIG_RMNET_DATA` không bật.
GNSS: `CONFIG_GNSS` không bật, nhưng modem có QMI LOC.

**Phân loại: HIGH** cho userspace QMI (ModemManager ≥1.18 có Voice interface
theo QMI), **MEDIUM** cho GNSS qua QMI LOC.

**Các bước:**

1. Đóng gói `libqmi`, `qrtr`, ModemManager (hoặc oFono) vào rootfs.
2. Bật `RMNET_DATA` nếu cần data; kiểm `rmnet*` netdev.
3. `mmcli -m 0`, `--signal`, SMS, APN, `curl` qua LTE.
4. SIM card status: đối chiếu struct libqmi thay vì đoán byte.
5. GNSS: thử `qmicli --loc-*` khi `pd-mapper` chạy; nếu có NMEA, viết cầu
   `gnss-share` hoặc daemon nhỏ.
6. Voice call: cần audio route call; đánh giá sau H4.

**Nghiệm thu:** SIM nhận, SMS, data; GNSS fix (nếu modem cho). Voice ghi rõ
đạt/không và lý do.

## 7. Fingerprint / NFC / IR

- **Fingerprint:** INCOMPATIBLE hiện tại. Không có driver mainline; Android HAL
  đóng (FPC/Goodix). Giữ nguyên trạng thái, không hứa.
- **NFC:** UNKNOWN phần cứng; không node, `CONFIG_NFC` không bật. Không đáng port trước khi chứng minh có chip.
- **IR:** DT có `spi-msm-codec-slave`; thiếu driver consumer. Có thể viết SPI
  driver đơn giản (S) nếu xác định được protocol IR.

## 8. Wi-Fi reliability / IPA (P1.5)

- WCSS bring-up chập chờn: log `wlfw port: none`, `echo ON > /dev/wlan` =
  Invalid argument. Thu serial log đầy đủ ở lần boot lỗi; kiểm thứ tự
  `qrtr-ns → rmtfs → pd-mapper → PIL modem → WLFW svc 69`.
- IPA WDI `ipa_wdi_reg_intf failed ret=-14`: xem `ipa3_add_hdr_usr`,
  DMA buffer alloc. Có thể do thiếu bộ nhớ hoặc thứ tự setup; tạm thời WLAN
  vẫn chạy qua đường phần mềm.
- Không sửa bằng cách tắt kiểm tra; phải có log trước/sau.
