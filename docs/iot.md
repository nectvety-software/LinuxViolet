# nova-iot — ứng dụng kết nối vi điều khiển IoT (ESP32 / ESP32-S3 / ESP32-C6)

Ứng dụng hệ thống NovaLinux cho phép điện thoại nói chuyện trực tiếp với board
ESP32 qua **Wi-Fi**, **Bluetooth** (SPP cổ điển và BLE) và **cổng USB Type-C**
(CDC-ACM / USB-UART), không cần máy tính trung gian.

- Binary: `/usr/bin/nova-iot` (C tĩnh aarch64, vẽ DRM/KMS trực tiếp qua `nova-ui`,
  cùng kiểu với `nova-weather` / `nova-calendar` / `nova-files`).
- Mã nguồn: `tools/iot/` (UI `main.c`, giao thức/lưu trữ `iot_core.c`, liên kết
  `iot_link.c`, driver `iot_wifi.c` `iot_bt.c` `iot_ble.c` `iot_usb.c`).
- Hiển thị trong shell với tên **IoT**; icon là tile pastel glossy `iot`
  (chip + sóng không dây) trong bộ icon màu VPEPixel
  (`D:/desktop-webapps/VPEPixel/tools/make_nova_app_icons.py` → `iot_128.vpe`
  → `tools/launcher/icons/nova_app_icons.h`, 128×128 RGB565 khoá trong suốt
  `0xFFFF`), gán cho builtin qua `builtin_tile_icon()` như 20 app còn lại.
  Glyph Material `sensors` (0xE51E) trong `shell_icons.c` chỉ còn là dự
  phòng khi không có tile art.

Vì sao không phải `.qeapp`: ABI QEAF v9 chỉ có socket TCP/UDP (`net.internet`);
không có HCI Bluetooth, RFCOMM, BLE GATT, mở cổng serial hay theo dõi cắm/rút
USB. `nova-iot` là app hệ thống native, dùng chung `nova-ui`, `nova-status`,
`nova-kb` (bàn phím + Telex + clipboard) và `nova-clipboard` như các app khác.

## Kiến trúc

```
tools/iot/
  main.c        giao diện cảm ứng: danh sách thiết bị, console, thêm thủ công, chẩn đoán
  iot.h         kiểu dữ liệu + API chung (protocol, link, transport)
  iot_core.c    bảng model, tên transport, đóng gói/đọc gói DISCOVER/HELLO,
                lưu /opt/state/iot_devices + iot_settings, log ring, ghép dòng RX
  iot_link.c    bảng 4 slot liên kết (IOT_MAX_LINKS), timeout 10 s, hàng đợi TX
  iot_wifi.c    quét UDP broadcast :4210, console TCP tới ip:port, chẩn đoán wlan0/IP
  iot_bt.c      HCI raw: quét classic + BLE, SPP RFCOMM, BLE GATT central FFE0
  iot_ble.c     hàm thuần xử lý ATT/HCI (MTU, read by group/type, write, notify, ACL H4)
  iot_usb.c     liệt kê ttyACM*/ttyUSB* qua sysfs, 8N1, xung reset DTR/RTS, chẩn đoán
  tests/iot_unit.c  unit test host (protocol, lưu trữ, log, BLE/HCI) — hiện 137 check
  preview.c     preview host (mock nova-ui + dữ liệu mẫu) → 15 màn hình PPM/PNG
  preview.sh    build + render preview
```

Luồng dữ liệu: UI (`main.c`) gọi `iot_link_start()` → `iot_link.c` chọn driver
theo `dev->transport` → driver kết nối; vòng lặp chính `tick()` gọi
`iot_link_pump()` mỗi vòng (kết nối, đọc, giải mã dòng, ghi log); lệnh gõ trên
bàn phím đi qua `iot_link_send_line()`. Mỗi thiết bị đang mở chiếm 1 trong 4
slot; khi đủ 4 slot và mở thiết bị mới, slot cũ nhất không ONLINE và không đang
xem sẽ được thu hồi.

## Giao thức NovaIoT/1

Văn bản, mỗi dòng một thông điệp. Kết thúc dòng chọn được trong console:
**LF** (mặc định), **CRLF**, **CR**; lựa chọn lưu ở `/opt/state/iot_settings`
(`eol=N`).

### Tìm kiếm thiết bị (Wi-Fi)

- Điện thoại broadcast UDP tới cổng **4210**: `NOVA-IOT/1 DISCOVER\n` (20 byte).
- Board trả lời unicast về địa chỉ nguồn:

  ```
  NOVA-IOT/1 HELLO model=ESP32-S3 name=ESP32-S3 phòng khách mac=A4:CF:12:6B:90:3E fw=1.4.2 port=4210
  ```

  Khóa nhận: `model`, `name`, `mac`, `ip`, `fw`, `port`. `model` được so khớp
  không phân biệt hoa thường, ưu tiên `ESP32-S3`/`ESP32S3` rồi `ESP32-C6`/`ESP32C6`
  rồi `ESP32`. Thiếu `port` → dùng mặc định 4210; thiếu `name` → dùng `model`
  hoặc địa chỉ IP.

### Console

Mọi dòng gửi qua TCP (cổng 4210 mặc định), RFCOMM, BLE hay serial đều là một
lệnh; thiết bị trả lời bằng các dòng văn bản. Mặc định của firmware tham chiếu:

| Lệnh | Trả lời |
|---|---|
| `ping` | `OK pong` |
| `status` | `OK uptime=<giây> heap=<byte> wifi_rssi=<dBm> temp=<°C>` |
| `led <chân> <0\|1>` | `OK led=<chân> state=on\|off` |
| `gpio read <chân>` | `OK gpio<chân>=<0\|1>` |
| `reboot` | `OK rebooting` rồi khởi động lại |

Giới hạn trong app: một dòng RX tối đa `IOT_LINE_MAX` = 240 ký tự (dòng dài hơn
bị cắt), log giữ 64 dòng gần nhất × 160 ký tự (cắt an toàn UTF-8), hàng đợi TX
512 byte, tên thiết bị 48 byte, địa chỉ 72 byte.

## Các transport

| `iot_transport` | Tên hiển thị | Cách hoạt động | Giá trị mặc định |
|---|---|---|---|
| `IOT_WIFI` (0) | Wi-Fi | Quét UDP broadcast :4210; console TCP tới `ip:port` | cổng TCP 4210 |
| `IOT_BT_SPP` (1) | Bluetooth SPP | Kênh RFCOMM qua HCI raw (không cần BlueZ) | kênh RFCOMM 1 |
| `IOT_BLE` (2) | Bluetooth LE | GATT central raw HCI: service `0xFFE0` | MTU 247 |
| `IOT_USB` (3) | USB Type-C | `/dev/ttyACM*` hoặc `/dev/ttyUSB*`, raw 8N1 | 115200 bit/s |

### BLE GATT

- Service `0xFFE0`; characteristic RX `0xFFE1` (write / write without response)
  nhận lệnh; characteristic TX `0xFFE2` (notify / indicate) trả lời; bật notify
  bằng cách ghi `0x0001` vào CCCD `0x2902`.
- State machine trong `iot_bt.c`: quét advertisement (lọc tên/FFE0/connectable)
  → tạo kết nối LE → `ATT_EXCHANGE_MTU_REQ` (247) → `READ_BY_GROUP_TYPE` tìm
  service → `READ_BY_TYPE` tìm characteristic + handle CCCD → ghi CCCD → ONLINE.
- Gói H4 ACL mang ATT trên L2CAP CID 4 (`iot_hci_build_acl` / `iot_hci_parse_acl`).

### USB Type-C

- Liệt kê qua `/sys/class/tty/ttyACM*` và `ttyUSB*` (đọc sysfs để lấy VID:PID,
  tên sản phẩm, driver); tự cập nhật khi cắm/rút (poll 1,5 s).
- Nhận diện chip cầu nối: CP210x `10C4:EA60`/`EA70`, CH340 `1A86:7523`,
  CH341 `1A86:5523`, CH9102 `1A86:55D4`, FTDI `0403:6001`/`6010`/`6015`,
  Espressif USB-Serial/JTAG `303A:1001`, USB CDC `303A:0002`.
- Mở cổng raw 115200 8N1 (tuỳ chỉnh 300…4 000 000); nút **reset** trong
  console phát xung DTR/RTS để đưa ESP32 về bootloader/chạy lại.

## Model được hỗ trợ

| Model | SoC | Wi-Fi | BT cổ điển | BLE | USB-C native |
|---|---|---|---|---|---|
| ESP32 | Xtensa LX6 2 nhân · 240 MHz | có | có | có | không (cần cầu USB-UART) |
| ESP32-S3 | Xtensa LX7 2 nhân · 240 MHz | có | không | có | USB CDC / Serial-JTAG `303A:1001` |
| ESP32-C6 | RISC-V 1 nhân · 160 MHz · Wi-Fi 6 | có | không | có | USB CDC |

Model được suy ra từ tên thiết bị/HELLO (`iot_model_from_name`) hoặc chọn theo
tên chip cầu nối khi quét USB.

## Giao diện cảm ứng

Đơn vị DP theo `ui_u = min(w,h)/360`; lề 16 dp; né thanh cử chỉ dưới (24–84 dp)
và thanh trạng thái trên. Toạ độ chạm trong debug channel là toạ độ **canvas**
(1080×2340 trên violet).

### Tab “Thiết bị”

- Thanh tiêu đề “IoT” + nhãn `NovaIoT/1`.
- Chip lọc: **Tất cả / Wi-Fi / Bluetooth / USB-C** (`filter = -1 / IOT_WIFI / 2 / IOT_USB`).
- Nút **Quét thiết bị** (đổi thành **Dừng quét** khi đang quét, kèm dòng ghi chú
  màu cam nếu một transport không khả dụng, ví dụ thiếu `hci0`) và nút **+**
  thêm thủ công.
- Danh sách thẻ thiết bị: biểu tượng transport, tên, chip model, dòng phụ
  (`ip:port` / `mac · kênh n` / `/dev/tty · baud` + chip/detail), nhãn “Đã lưu”;
  cuộn dọc, thanh cuộn accent bên phải khi danh sách dài quá khung.
- Trạng thái rỗng: “Đang quét thiết bị…” / “Chưa có thiết bị” + gợi ý.
- Quét: Wi-Fi UDP + Bluetooth/BLE HCI + USB enumerate, tự dừng sau 12 s, toast
  tổng số thiết bị mới; thiết bị trùng `transport+address+port` được cập nhật.

### Tab “Chẩn đoán”

- Thẻ **Wi-Fi**: giao diện `wlan0`, địa chỉ IP, trạng thái up/down, cổng UDP/TCP 4210.
- Thẻ **Bluetooth**: kết quả `iot_bt_diag` (có/không `hci0`, rfkill mềm/cứng,
  thông báo lỗi cụ thể), ghi chú SPP RFCOMM / BLE FFE0.
- Thẻ **USB Type-C**: danh sách `ttyACM/ttyUSB`, module driver đã nạp
  (`cdc_acm`, `cp210x`, `ch341`, `ftdi_sio`…), vai trò cổng (host/device/chưa xác định).
- Thẻ **Giao thức NovaIoT/1** và 3 thẻ model ESP32 / ESP32-S3 / ESP32-C6
  (SoC, Wi-Fi, BT cổ điển, BLE, USB-C native). Cuộn dọc khi nội dung dài.

### Màn hình console (mở từ một thẻ thiết bị)

- Thanh tiêu đề tên thiết bị + nút quay lại.
- Hàng thông tin: chip transport, địa chỉ, chip model.
- Hàng hành động: nút chính **Kết nối** / **Huỷ kết nối** / **Ngắt kết nối** /
  **Kết nối lại**; nút vuông **Lưu/Bỏ lưu** (lưu vào `/opt/state/iot_devices`),
  **Reset DTR/RTS** (chỉ USB), **Xoá thiết bị**.
- Hàng trạng thái: chấm màu + chuỗi trạng thái liên kết (ví dụ “Đã kết nối”,
  “Đang kết nối…”, “Hết thời gian kết nối”, lỗi cụ thể).
- Hàng kiểu kết thúc dòng: **LF / CRLF / CR** + bộ đếm `TX n · RX n` byte.
- Khung log nền tối: dòng mới nhất ở dưới cùng, nhãn `--` (INFO), `TX`, `RX`,
  `!!` (lỗi); trạng thái rỗng “Chưa kết nối” / “Chưa có dữ liệu”.
- Ô nhập lệnh + nút gửi; chạm ô nhập mở bàn phím hệ thống (`nova-kb`: Telex
  tiếng Việt cho tên thiết bị, clipboard, phím 123/abc/enter). Gửi khi chưa
  ONLINE → toast “Chưa kết nối thiết bị”.

### Màn hình thêm thiết bị

- Chọn transport: **Wi-Fi / BT SPP / BLE / USB-C** (tự đặt cổng mặc định
  4210 / 1 / — / 115200).
- Trường địa chỉ (IPv4 / `/dev/ttyACM0` / MAC `AA:BB:CC:DD:EE:FF`), cổng
  (TCP 1–65535, RFCOMM 1–30, baud 300–4 000 000; BLE ẩn trường này), tên hiển thị
  tuỳ chọn. MAC được chuẩn hoá hoa + dấu `:`; USB tự thêm tiền tố `/dev/`.
- **Huỷ** / **Lưu & kết nối**: kiểm tra hợp lệ, chống trùng, tối đa 24 thiết bị
  (`MAX_DEVS`), lưu vào `/opt/state/iot_devices` rồi mở console và kết nối ngay.

### Lưu trữ

- `/opt/state/iot_devices`: mỗi dòng `transport|name|address|port|model|detail`,
  chỉ ghi các thiết bị có `saved=1`; nạp lại khi khởi động.
- `/opt/state/iot_settings`: `eol=N`.
- `NOVA_IOT_STATE_DIR` chỉ dùng cho preview host (mặc định `/opt/state`).

## Vòng đời & debug

- Cử chỉ `HOME` / `RECENTS` / `NOTIF`: lưu backdrop (`nv_save_backdrop` khi mở
  Control Center), ghi `/opt/state/after_app`, `nv_ui_release()`, `raise(SIGSTOP)`;
  khi `SIGCONT` thì `nv_ui_init()` lại và vẽ lại màn hình hiện tại.
- `BACK`: đóng bàn phím → rời console → đóng form thêm → từ Chẩn đoán về Thiết bị
  → thoát app.
- Debug channel (giống `nova-files`/`nova-weather`): ghi `/opt/state/debug/appcmd`
  với `tap x y`, `scroll n` (cuộn danh sách thiết bị / chẩn đoán), `quit`; tạo
  `want_frame` để app ghi `/opt/state/debug/frame.ppm`.
- `NV_EV_KEY` với mã phím `116` (VOLUMEDOWN) thoát app — dùng cho test headless.

## Build

### Trên thiết bị (WSL, aarch64 glibc tĩnh)

`make_rootfs.sh` biên dịch riêng khối `nova-iot` (sau vòng lặp các app UI kit)
và thêm `usr/bin/nova-iot` vào danh sách kiểm tra bắt buộc:

```
aarch64-linux-gnu-gcc-12 -static -Os -s -I"$VQE_UI_INC" \
    -I/mnt/d/os-system/LinuxViolet/tools/iot \
    -I/mnt/d/os-system/LinuxViolet/tools/vqg/engine \
    -o "$RF/usr/bin/nova-iot" \
    .../tools/iot/main.c .../tools/iot/iot_core.c .../tools/iot/iot_link.c \
    .../tools/iot/iot_ble.c .../tools/iot/iot_wifi.c .../tools/iot/iot_bt.c \
    .../tools/iot/iot_usb.c $VQE_UI_LIBS -lm
```

`tools/build-ui.sh` cũng có khối tương ứng (ghi ra `out/ui/nova-iot`). Shell
đăng ký app tại `tools/shell/shell_core.c` (`BUILTINS[]` mục `{ "iot", "IoT" }`
và nhánh `shell_launch()` → `/usr/bin/nova-iot`); icon tile màu `iot` nằm
trong `tools/launcher/icons/nova_app_icons.h` (sinh bằng
`tools/launcher/gen_color_icons.py` từ `Documents/VPE Pixel/tile/nova_apps/iot_128.vpe`,
nguồn `make_nova_app_icons.py` của VPEPixel; `builtin_tile_icon()` tra bảng
`nova_app_icons` theo id `iot`). Fallback glyph trong
`tools/shell/shell_icons.c` (`"iot"` → `sensors 0xE51E`, thêm `usb 0xE1E0`,
`usb`/`bluetooth`/`esp` trong bảng ánh xạ), màu tại `tint_for_app`
(`tools/shell/shell_screens.c`) và `vq_tint` (`tools/shell-vq/screens_chrome.c`).

> **Hot-swap / deploy:** rootfs là initramfs (`rootfs on / type rootfs`, tmpfs)
> nên mọi thứ chép vào `/usr/bin` chỉ sống trong RAM tới lần reboot kế tiếp.
> Khi hot-swap `nova-shell` có tile IoT thì phải chép **kèm** `/usr/bin/nova-iot`
> (ví dụ trích `usr/bin/nova-iot` từ initramfs LZMA-alone trong
> `out/boot-novalinux.img`; bản 18/12 16:29 có sha256 `db314f3c…`), nếu thiếu
> `shell_launch()` gặp `access(path, X_OK) != 0` và báo toast **“IoT: không mở
> được”**. Muốn bền qua reboot phải flash `boot` chứa `usr/bin/nova-iot`.
> Chạy `/usr/bin/nova-iot` trực tiếp từ SSH khi shell đang giữ DRM sẽ báo
> `drm: init fail stage=7 errno=13` — hãy mở qua tile trên shell.

### Kiểm chứng không cần thiết bị

```bash
# 1. Unit test giao thức/lưu trữ/BLE (host)
gcc -O1 -Itools/iot -o out/iot/iot-unit.exe \
    tools/iot/tests/iot_unit.c tools/iot/iot_core.c tools/iot/iot_ble.c
./out/iot/iot-unit.exe          # iot_unit: 137 checks, 0 failures

# 2. Cross-compile kiểm tra đúng target aarch64 tĩnh (zig)
zig cc -target aarch64-linux-musl -static -Os -Itools/ui-kit -Itools/iot \
    -Itools/vqg/engine -o out/iot/nova-iot \
    tools/iot/main.c tools/iot/iot_core.c tools/iot/iot_link.c \
    tools/iot/iot_ble.c tools/iot/iot_wifi.c tools/iot/iot_bt.c \
    tools/iot/iot_usb.c tools/ui-kit/nova-ui.c tools/ui-kit/nova-volume.c \
    tools/ui-kit/nova-gesture.c tools/ui-kit/nova-status.c \
    tools/ui-kit/nova-kb.c tools/ui-kit/nova-clipboard.c -lm

# 3. Preview giao diện trên host (không DRM) → out/iot-preview/*.png
bash tools/iot/preview.sh
```

Preview dùng `preview.c` thay `nova-status.c` bằng mock (vì `nova-status.c`
cần `sys/socket.h` không có trên MinGW) và mock toàn bộ driver transport, nên
render được 15 khung: danh sách (đủ transport / lọc Bluetooth / đang quét /
rỗng), console (online + log / mở bàn phím / chưa kết nối), form thêm (đóng /
mở bàn phím), chẩn đoán (đầu / cuộn tới model), và 4 khung theme sáng.

## Yêu cầu phần cứng / kernel trên violet và blocker

| Transport | Trạng thái trên violet | Ghi chú |
|---|---|---|
| **Wi-Fi** | Sẵn sàng | `wlan0` hoạt động; app mở UDP broadcast + TCP tới board cùng mạng LAN. Board cần nối Wi-Fi (ví dụ ESP32 làm SoftAP `192.168.4.1` hoặc cùng router với điện thoại). |
| **Bluetooth** (SPP + BLE) | **Bị chặn** | Không có `hci0`: WCN3990 chưa nạp được firmware TLV (thiếu reset GPIO trong Device Tree — xem `docs/bluetooth.md`). App phát hiện và báo rõ trong Chẩn đoán/quét; khi `hci0` xuất hiện, driver HCI raw sẽ dùng được ngay (không phụ thuộc BlueZ). |
| **USB Type-C** | **Một phần** | Cổng USB-C trên violet cần chế độ host/OTG (extcon/DWC3) và kernel phải có `CONFIG_USB_ACM`, `CONFIG_USB_SERIAL`, `CONFIG_USB_SERIAL_CP210X`, `CONFIG_USB_SERIAL_CH341`, `CONFIG_USB_SERIAL_FTDI_SIO`, `CONFIG_USB_SERIAL_GENERIC`; hiện `kernel/novalinux.config` (rút gọn) chưa có các mục này. Chưa có thì Chẩn đoán báo “Không có ttyACM / ttyUSB” và liệt kê module còn thiếu. |

Để bật Bluetooth/USB cần sửa Device Tree + `kernel/novalinux.config`, build lại
kernel trong WSL rồi **flash `boot` (hoặc `recovery`) sau khi người dùng xác nhận**
— không tự động flash. Wi-Fi hoạt động ngay với bản hiện tại.

## Firmware ESP32 tham chiếu (NovaIoT/1)

### Wi-Fi: UDP discovery + TCP console

```cpp
// Arduino ESP32 core (ESP32 / ESP32-S3 / ESP32-C6)
#include <WiFi.h>
#include <WiFiUdp.h>

WiFiUDP udp;
WiFiServer srv(4210);

void setup() {
  Serial.begin(115200);
  WiFi.begin("NovaLab", "matkhau");       // hoặc WiFi.softAP("ESP32-Setup")
  while (WiFi.status() != WL_CONNECTED) delay(200);
  udp.begin(4210);
  srv.begin();
}

void handleLine(WiFiClient &c, String l) {
  if (l == "ping") c.println("OK pong");
  else if (l == "status")
    c.printf("OK uptime=%lus heap=%u wifi_rssi=%d temp=28.5\n",
             millis() / 1000, ESP.getFreeHeap(), WiFi.RSSI());
  else if (l.startsWith("led ")) {
    int pin = l.substring(4).toInt();
    int on  = l.substring(l.lastIndexOf(' ') + 1).toInt();
    digitalWrite(pin, on ? HIGH : LOW);
    c.printf("OK led=%d state=%s\n", pin, on ? "on" : "off");
  } else if (l == "reboot") { c.println("OK rebooting"); delay(100); ESP.restart(); }
  else c.println("ERR unknown command");
}

void loop() {
  int n = udp.parsePacket();
  if (n) {
    char b[64] = {0};
    udp.read(b, sizeof(b) - 1);
    if (!strncmp(b, "NOVA-IOT/1 DISCOVER", 19)) {
      char rep[160];
      snprintf(rep, sizeof(rep),
        "NOVA-IOT/1 HELLO model=%s name=ESP32-%s fw=1.0.0 port=4210\n",
#ifdef CONFIG_IDF_TARGET_ESP32S3
        "ESP32-S3", "S3"
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
        "ESP32-C6", "C6"
#else
        "ESP32", "Dev"
#endif
      );
      udp.beginPacket(udp.remoteIP(), udp.remotePort());
      udp.write((const uint8_t *)rep, strlen(rep));
      udp.endPacket();
    }
  }
  WiFiClient c = srv.available();
  if (c) {
    while (c.connected()) {
      if (c.available()) { String l = c.readStringUntil('\n'); l.trim(); handleLine(c, l); }
      delay(5);
    }
    c.stop();
  }
  delay(5);
}
```

### BLE GATT (FFE0 / FFE1 / FFE2)

Dùng thư viện BLE của Arduino core (ESP32-S3/C6 dùng NimBLE hoặc Bluedroid):

```cpp
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

BLECharacteristic *tx;

class RxCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String v = c->getValue().c_str();
    tx->setValue(("OK " + v).c_str());   // thay bằng xử lý lệnh như trên
    tx->notify();
  }
};

void setupBLE() {
  BLEDevice::init("ESP32-C6 IoT");
  BLEDevice::setMTU(247);
  BLEServer *s = BLEDevice::createServer();
  BLEService *svc = s->createService(BLEUUID((uint16_t)0xFFE0));
  BLECharacteristic *rx = svc->createCharacteristic(
      BLEUUID((uint16_t)0xFFE1),
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new RxCb());
  tx = svc->createCharacteristic(
      BLEUUID((uint16_t)0xFFE2),
      BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_INDICATE);
  tx->addDescriptor(new BLE2902());
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(BLEUUID((uint16_t)0xFFE0));
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}
```

### Bluetooth SPP cổ điển (chỉ ESP32 gốc có BT classic)

```cpp
#include <BluetoothSerial.h>
BluetoothSerial SerialBT;

void setup() {
  SerialBT.begin("ESP32-SPP");   // kênh RFCOMM mặc định 1
}
void loop() {
  if (SerialBT.available()) {
    String l = SerialBT.readStringUntil('\n'); l.trim();
    if (l == "ping") SerialBT.println("OK pong");
    // ... các lệnh khác như trên
  }
  delay(5);
}
```

Sau khi nạp firmware, trên điện thoại: tab **Thiết bị** → **Quét thiết bị**
(Wi-Fi tự tìm thấy qua HELLO; Bluetooth xuất hiện dạng `mac · kênh n`), hoặc
**+** → chọn transport → nhập địa chỉ → **Lưu & kết nối**.

### USB Type-C (không cần firmware riêng cho ESP32-S3/C6)

- ESP32-S3 (`303A:1001`, USB Serial/JTAG) và ESP32-C6 (USB CDC) cắm cáp USB-C
  vào điện thoại sẽ hiện `ttyACM*` khi kernel đã bật `CONFIG_USB_ACM` và cổng
  ở vai trò host; console là UART USB mặc định của board (`Serial`).
- ESP32 gốc cần module cầu USB-UART (CP2102, CH340, FTDI…) → `ttyUSB*`; nạp
  firmware qua Arduino/`esptool` như bình thường trên máy tính, sau đó cắm vào
  điện thoại để dùng console. Nút **reset** trong app phát xung DTR/RTS để đưa
  board về chế độ chạy lại.
