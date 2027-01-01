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

## 7. Trạng thái đã chạy trên máy (31/12/2026)

- **Controller lên được**: boot kernel `#9` (build `Thu Dec 31 09:28:45 UTC 2026`),
  dmesg báo `QCA setup on UART is completed`, `hci0` xuất hiện, `btmgmt find`
  quét thấy thiết bị LE (RSSI -49/-96). Không còn `0xfc00 tx timeout`,
  `Failed to send TLV segment` hay `Failed to download patch`.
- **Patch không nạp lại**: WCN3990 giữ patch qua các lần boot; khi
  `qca_patch_ver != 0` (`Patch :0x00000001`) `btqca.c` in
  `QCA patch 0x1 already loaded, skipping download` rồi nhảy thẳng tới HCI_Reset.
  Nạp lại patch/NVM vào chip đã patch bị từ chối (`TLV with error stat 0x0
  rtype 0x4 (0x5)`, `Failed to download NVM (-5)`) nên nhánh này là bắt buộc.
- **BD_ADDR**: vì NVM không nạp được, controller khởi động với
  `No valid BDA, create random one` (`00:00:00:00:5A:AD`). `rootfs-overlay/init`
  sinh một địa chỉ locally-administered cố định, lưu ở `/opt/bluetooth/bdaddr`
  (userdata nên giữ qua các lần flash) và gán lại mỗi lần boot bằng
  `btmgmt power off` → `btmgmt public-addr <MAC>` → `btmgmt power on`.
- **btattach**: `tools/bt/btattach.c` có `reset_cmd_ok()` dọn reply cũ và thử
  `HCI_Reset` tối đa 6 lần ở 115200 và 3 Mbaud trước khi mở UART; log ở
  `/tmp/btattach.log`, log gán địa chỉ ở `/tmp/btaddr.log`, bluetoothd ở
  `/tmp/bluetoothd.log`.
- **Thử ghép đôi (31/12/2026)**: quét thấy Nokia225 `20:A9:9B:8D:CA:F4`
  (BR/EDR, RSSI -28); `bluetoothctl pair` ba lần trả `hci0 ... type BR/EDR
  connect failed (status 0x04, Connect Failed)`, HCI `0x04` = Page Timeout vì
  điện thoại không ở chế độ chờ ghép đôi. Hai thiết bị LE thử `connect` không
  có GATT/profile nên đóng ngay (`Disconnected - org.bluez.Reason.Local`).
- Còn thiếu để coi là hoàn chỉnh: pair thật với một thiết bị Bluetooth
  (bàn phím/tai nghe) đã bật chế độ ghép đôi và kiểm tra hồ sơ HID/A2DP sau
  khi ghép.

## 8. Đổi tên máy và phát hiện (discoverable)

Toàn bộ đi qua `org.bluez.Adapter1` trên `hci0`, không cần sửa driver kernel.

- **Tên hiển thị (Alias)**: `bluetoothctl system-alias "<tên>"` (ghi property
  `Alias`); `bluetoothd` gửi `Write Local Name` xuống WCN3990. Tên được lưu
  trong `/var/lib/bluetooth/<MAC>/settings` (`/var/lib/bluetooth` là symlink
  sang `/opt/bluetooth`, nên nằm trên userdata) **và** shell ghi lại vào
  `/opt/bluetooth/name`; `rootfs-overlay/init` đọc file đó mỗi lần boot rồi
  áp lại (thử 5 lần, vì `bluetoothctl` ngay sau khi `hci0` xuất hiện đôi khi
  trả `No default controller available`).
- **Mặc định**: `/etc/bluetooth/main.conf` (nằm trong `rootfs-overlay`) đặt
  `Name = LinuxViolet-Phone`, `Class = 0x5A020C`, `DiscoverableTimeout = 0`,
  `PairableTimeout = 0`, `AlwaysPairable = true`. Máy báo
  `Name: LinuxViolet-Phone`, `Class: 0x0008020c`.
- **Phát hiện**: bật/tắt bằng `bluetoothctl discoverable on|off` (kèm
  `pairable on|off`). `DiscoverableTimeout = 0` nên không tự tắt sau 180 s;
  trạng thái nằm trong file `settings` nên giữ qua reboot (đã kiểm chứng:
  `Discoverable: yes`, `Pairable: yes`, `Alias: LinuxViolet-Phone` sau khi
  khởi động lại).
- **Trong shell** (`tools/shell-vq/screens_system.c`, màn Settings → Bluetooth):
  hai hàng mới "Tên thiết bị" (mở bàn phím OS, `Lưu tên`/`Huỷ`, giữ Backspace
  xoá nhanh theo từ qua `kb_rep_ctx = 4`) và "Có thể được phát hiện"
  (công tắc gọi `vq_bt_discoverable_toggle()`). Dòng chân trang hiển thị tên
  hiện tại thay cho chữ "NovaLinux" cũ.
- **BLE advertising** (gói beacon/GATT riêng) không dùng `Discoverable` mà qua
  `org.bluez.LEAdvertisingManager1` — chưa có nhu cầu nên chưa làm.
- Xem trước giao diện trên host: `SHELL_SCREEN=bt` hoặc `SHELL_SCREEN=bt-name`
  sau khi chạy `bash tools/shell/preview.sh`.

## 9. Hộp thoại xác nhận ghép đối (Pairing & Trust modal)

Luồng: thiết bị ngoài tạo yêu cầu ghép đối → `bluetoothd` chọn phương thức
SSP và gọi `org.bluez.Agent1` → agent của NovaLinux ghi yêu cầu ra file →
shell hiện modal toàn màn hình → người dùng chọn → agent trả lời
`bluetoothd` → thiết bị được đánh dấu tin cậy.

- **Agent**: `tools/bt/nova-btagent.c`, cài vào `/usr/bin/nova-btagent`, chạy
  nền bởi `rootfs-overlay/init` ngay sau `bluetoothd`. Chương trình nói trực
  tiếp giao thức D-Bus (không có libdbus dev trong toolchain cross nên giữ
  binary tĩnh), thực hiện `AUTH EXTERNAL` uid 0, `Hello`, rồi
  `org.bluez.AgentManager1.RegisterAgent("/org/bluez/nova", "DisplayYesNo")`.
- **Giao tiếp với shell**: agent ghi `/opt/state/bt_pair.req`
  (`<mac> <có_passkey> <passkey>`) và chờ tối đa 30 s; shell trả lời
  `yes`/`no` trong `/opt/state/bt_pair.ans`. Khi nhận `yes`, agent trả về
  method return cho `bluetoothd` rồi chạy `bluetoothctl trust <mac>`; khi
  `no` hoặc hết giờ, agent trả `org.bluez.Error.Rejected`.
- **Phương thức đã xử lý**: `RequestConfirmation` (SSP numeric comparison),
  `RequestAuthorization`, `AuthorizeService`, `DisplayPasskey`,
  `DisplayPinCode`, `Cancel`, `Release`; `RequestPinCode`/`RequestPasskey`
  bị từ chối (không dùng PIN legacy).
- **UI**: `vq_build_btpair()` trong `tools/shell-vq/screens_system.c` — card
  giữa màn hình (nền mờ), tên + MAC thiết bị, mã xác nhận 6 chữ số nếu có,
  hai nút **Từ chối** và **Tin cậy & Ghép nối**. Modal được dựng thay cho màn
  hình hiện tại (cùng cơ chế với `vq_build_shield`), nên nó nằm trên mọi
  màn hình của shell; chạm được chặn ở đầu `handle_event()` trong
  `nova-shell-vq.c`. Shell dò file mỗi vòng lặp qua `vq_btpair_poll()`.
- **Giới hạn**: khi một app native chiếm toàn màn hình (Firefox/nova-camera
  chạy DRM riêng) thì shell không vẽ được, nên modal chỉ hiện khi shell đang
  ở trên màn hình (home, settings, khóa…). Log của agent ở `/tmp/btagent.log`.
- **Xem trước giao diện**: `SHELL_SCREEN=btpair` sau khi chạy
  `bash tools/shell/preview.sh` (dùng dữ liệu mẫu Nokia225 / 482913).

## FM-HCI trên UART Bluetooth (WCN3990)

Khối FM của WCN3990 không có driver riêng giao tiếp I²C: nó nhận lệnh
**FM-HCI** (`0x11` host → chip, `0x14` chip → host) trên **cùng `/dev/ttyHS0`**
với Bluetooth. Chip chỉ xử lý FM-HCI sau khi được nạp RAM patch 0x0002 +
NVM (có FM NVM); tiền nạp `qca-fwload` (`tools/bt/qca-fwload.c`) chạy trong
`init` ngay trước `btattach` để làm việc đó (EDL VER → patch TLV nếu cần →
NVM đã sửa tag 17/27 → wake+HCI_Reset). Khi rảnh > ~100 ms lõi FM ngủ, cần
byte wake `0xFD` (IBS wake).

Trong kernel, `hci_qca.c` (vá bởi `kernel/fm/kernel-fm.patch`) đăng ký gói
`0x14` vào `qca_recv_pkts` → `qca_fm_hci_rx()`, và xuất
`qca_fm_hci_send()` để driver V4L2 `qca-fm` (`kernel/fm/qca-fm.c`,
`/dev/radio0`, `CONFIG_RADIO_QCA_FM=y`) gửi lệnh FM. Chi tiết chuỗi lệnh,
firmware và trạng thái build/chưa flash: [`fm-radio.md`](fm-radio.md).
