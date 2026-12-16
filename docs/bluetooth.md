# Bluetooth WCN3990 trên violet (SM6150)

> **Đính chính 2026-12-16:** kiểm tra `sm6150.dtsi` cho thấy node BT **đã có**
> `qca,bt-vdd-core/pa/ldo-supply` (pm6150l_l1/l2/l10); phần **thiếu là GPIO
> reset/enable**. Nhánh CAF 4.14 `btqca.c` không có code WCN3990 (chỉ ROME) →
> cần backport từ mainline `hci_qca`/`btqca`. Chi tiết:
> `DEVICE_TREE_AUDIT.md` và `DRIVER_PORTING_GUIDE.md`.

## 1. Kiến trúc phần cứng

WCN3990 là module combo **Wi-Fi 5 (802.11ac 2x2) + Bluetooth 5.0** dùng trên
Redmi Note 7 Pro (violet, Snapdragon 675 / SM6150) và nhiều máy Snapdragon
675/710/845.

- **Wi-Fi** đi qua bus **SNOC** (qcacld + icnss) - đã hoạt động trong OS này.
- **Bluetooth** là controller riêng, giao tiếp với SoC qua **HSUART**
  (Qualcomm GENI Serial Engine) với RTS/CTS:
  - tốc độ cao tới **3.2 Mbps hoặc 4 Mbps** (`max-speed` trong DT),
  - HCI transport kiểu H4/QCA trên UART device `/dev/ttyHS0`,
- **Nguồn**: các đường PMIC `VDDIO 1.8V`, `VDD_XTAL`, `VDD_PA`… khai báo trong
  Device Tree; thiếu một regulator thì chip không trả lời gói khởi tạo HCI.

## 2. Hai đường driver khác nhau hoàn toàn

| | Mainline (postmarketOS, QeafdropOs thuần Linux) | Downstream CAF (repo này, LineageOS sm6150 4.14) |
|---|---|---|
| Transport | `hci_qca` + `btqca` qua **serdev** | `hci_uart` line-discipline trên tty (cần userspace attach) |
| DT | node `compatible = "qcom,wcn3990-bt"` **nằm trong node UART**, kèm `vddio/vddxo/vddrf/vddch0-supply`, `max-speed = <3200000>` | DTB stock violet: `bt_wcn3990` node riêng dưới `/soc`, chỉ có `qca,bt-vdd-core/ldo/pa-supply`; **không có node serdev con trong UART** |
| Firmware | `qca/crbtfw21.tlv` + `qca/crnv21.bin` qua TLV download | `btqca` 4.14 gốc chỉ biết ROME/HST/GNA; **đã vá** nhận WCN3990 và nạp `qca/crbtfw21.tlv` + `crnv21.bin` |
| Config | `CONFIG_BT_HCIUART[_SERDEV][_QCA]`, `CONFIG_BT_QCA`, `CONFIG_SERIAL_QCOM_GENI`, … | đã bật `BT_HCIUART(_SERDEV)(_QCA)`, `BT_HIDP`, `UHID`, `SERIAL_DEV_BUS`; kernel vẫn là CAF 4.14 |

## 3. Trạng thái thực tế trên máy (đã đo)

- **Đo lại 2026-12-14**: sau reboot, chip luôn trả lời ở 115200 (`HCI_Reset` +
  `0xfc00` → `qca_ver=0x40020140000a0201`) - reboot đưa chip về trạng thái
  sạch dù không có reset GPIO.
- `qca_setup` chỉ đọc được version nếu có `HCI_Reset` ngay trước khi gắn
  line-discipline (lệnh đầu tiên của driver là `0xfc00`, chip không trả lời
  khi chưa "đánh thức"). `btattach wake` làm việc này; sau đó driver đọc được
  version và bắt đầu nạp `qca/crbtfw21.tlv`.
- **Nạp firmware vẫn hỏng**: sender TLV của CAF gửi cả file như một chuỗi
  byte (không parse header TLV), còn `crbtfw21.tlv` là TLV thật
  (`type_len=0x03707801`, patch header 24 byte, payload 225120 byte,
  chữ ký 256 byte). Đo bằng `btattach tlvstream` (gửi 927 segment 243 byte):
  chip trả ~926 ACK, 124 ACK có `result=0x10`; gửi có nhịp (chờ ACK từng
  segment) thì chip không trả ACK nào → ACK được sinh theo lô, cần hiểu
  giao thức trước khi sửa driver.
- `tools/bt/btattach.c` có thêm `probe [raw]`, `wake`, `tlv <file> <off> <len>`
  và `tlvstream <file>` để tiếp tục thí nghiệm từ userspace, không cần flash.
- `bt_power soc:bt_wcn3990` probe OK nhưng thiếu regulator (`qca,bt-vdd-*`
  không có trong DT) và **không có reset GPIO**; các regulator thực tế của BT
  (`pm6150l_l1/l2/l10`) đều **đang bật**.
- Firmware BT nằm ở phân vùng riêng **`bluetooth` (p38, FAT16)**:
  `crbtfw21.tlv`, `crnv21.bin`… (`init` mount ro tại `/btfw` và symlink vào
  `/lib/firmware/qca/`).
- **Chip sống**: probe HCI thô nhận `HCI_Reset` và cả lệnh QCA version
  `0xfc00`. Tốc độ UART của chip **giữ trạng thái qua reboot** (không có reset
  GPIO): có lúc 115200, có lúc 3 Mbaud.
- `tools/bt/btattach.c` tự dò tốc độ trước khi gắn HCI line-discipline;
  trước khi vá btqca, `qca_setup` hỏng (`Frame reassembly failed`,
  `0xfc00 tx timeout`); sau khi vá cần đo lại trên máy.
- `btattach probe /dev/ttyHS0` in ra reply của `HCI_Reset` và `0xfc00`
  (QCA_GET_TARGET_VERSION) ở từng tốc độ — dùng output này để chọn firmware.
- **Đã vá btqca cho WCN3990**: nhận version `0x40020140/0x0a/0x0201`, tăng
  giới hạn patch lên 512 KiB và nạp `qca/crbtfw21.tlv` + `qca/crnv21.bin`
  (chính là file trên phân vùng `bluetooth`). Cần kiểm chứng live rằng
  `qca_setup` hoàn tất và BD_ADDR ổn định.

## 4. BlueZ userspace (đã tích hợp trong rootfs)

- Package Alpine: `bluez` 5.88 (`bluetoothd`, `bluetoothctl`), `bluez-btmgmt`
  (`btmgmt`), `dbus` 1.16.6 (`dbus-daemon`) cùng dependency
  (`glib`, `libexpat`, `libffi`, `libintl`, `pcre2`, `json-c`, `eudev-libs`,
  `readline`, `libncursesw`); giải nén thủ công trong `build/make_rootfs.sh`.
- `init` tạo `/run/dbus`, giữ `machine-id`, khởi động `dbus-daemon --system`,
  rồi (sau `rfkill unblock bluetooth` và `btattach`) chạy
  `/usr/lib/bluetooth/bluetoothd -n` (log `/tmp/bluetoothd.log`), tiếp đó
  `/usr/bin/bluealsad -p a2dp-source` (log `/tmp/bluealsa.log`).
- Ghép đôi được lưu trên userdata: `/var/lib/bluetooth` là symlink tới
  `/opt/bluetooth` khi `/opt` mount được, nên pairing/adapter info sống qua
  reboot.
- Profile có sẵn trong bluetoothd: HIDP/UHID (bàn phím, chuột, tay cầm),
  A2DP/AVDTP, AVRCP, GATT/LE. `CONFIG_BT_HIDP`, `CONFIG_UHID`,
  `CONFIG_BT_HS`, `CONFIG_BT_LE`, `CONFIG_BT_BREDR` đã bật trong kernel.
- Dùng trên máy (qua SSH RNDIS): `bluetoothctl`, rồi
  `power on`, `agent on`, `default-agent`, `scan on`, `pair <MAC>`,
  `trust <MAC>`, `connect <MAC>`; `btmgmt info` để xem trạng thái.
- Giới hạn hiện tại:
  - **A2DP phát nhạc** hoạt động qua **BlueALSA** (`bt-audio tone|play`),
    không cần soundcard ADSP — xem `audio.md`.
  - **HFP gọi điện** cần SCO (controller định tuyến SCO qua HCI) và một
    telephony stack; kernel chưa bật `CONFIG_SND_SOC_BT_SCO` và OS không có
    modem voice, nên tiếng/mic cuộc gọi chưa dùng được.
  - **Tay cầm chơi game** dùng HID: khả thi ở mức input (`/dev/input/event*`
    qua uhid); ứng dụng phải đọc evdev — launcher hiện chỉ dùng input cho UI.

## 5. Hướng để BT hoạt động

1. **Port WCN3990 vào btqca downstream**: nhận diện version của WCN3990, dùng
   `qca/crbtfw21.tlv` + `qca/crnv21.bin` (bộ parse TLV đã có sẵn), xử lý
   baud/reset đúng (kernel patch hiện tại: `kernel/qca-bt-init-speed.patch`,
   `init_speed = 0` để tôn trọng tốc độ btattach dò được).
2. **BlueZ userspace** (`bluez` + `dbus` trong rootfs) cho ghép đôi/HID — đã có.
3. **A2DP** đã hoạt động qua BlueALSA, không cần soundcard (`audio.md`).
   **HFP/telephony** vẫn cần SCO + modem voice; chưa có.

Tham chiếu mainline: `drivers/bluetooth/hci_qca.c`, `btqca.c`,
`Documentation/devicetree/bindings/net/qualcomm-bluetooth.yaml`.

## 6. HAL và công cụ (tools/bt/hal/)

- `qeaf_bt_hal.{h,c}` - HAL C thuần, giao tiếp **HCI socket thô + rfkill**,
  không cần BlueZ/D-Bus/Android: `bt_hal_init`, `bt_hal_set_power`,
  `bt_hal_start_scan` (inquiry + LE scan, callback từng thiết bị),
  `bt_hal_pair_and_connect` (SSP Just Works tự chấp nhận),
  `bt_hal_get_connected_devices`, `bt_hal_cleanup`.
- `bt_diag.c` - CLI: `bt_diag status | scan | pair MAC | devs | power on|off`.
- `CMakeLists.txt` + `cmake/aarch64-linux-gnu.cmake` - cross-compile.
- `udev/99-qca-wcn3990-bt.rules` + `scripts/qca-bt-setup.sh` - cho hệ có udev:
  unblock rfkill, kiểm tra firmware, sinh MAC ổn định từ SoC serial và áp
  bằng `btmgmt` nếu có.
- `dts/sm6150-violet-bt.dtsi` - node serdev mainline-style.
- `docs/DEFCONFIGS.md` - danh sách cờ đầy đủ cho cả hai nhánh kernel.

Build kiểm chứng: `aarch64-linux-gnu-gcc-12 -Wall -Wextra qeaf_bt_hal.c
bt_diag.c` sạch; `bt_diag` được cài vào rootfs tại `/usr/bin/bt_diag`.
