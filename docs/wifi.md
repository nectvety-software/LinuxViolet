# Wi-Fi trên NovaLinux (violet)

> **Cập nhật 2026-12-16:** wlan0 nối WPA2 + DHCP được. Hai lỗi runtime còn mở:
> IPA WDI offload `ipa_wdi_reg_intf failed ret=-14` khi nối lại (lưu lượng vẫn
> qua đường phần mềm) và WCSS bring-up chập chờn (có lần không thấy WLFW service
> 69). Chi tiết trong `HARDWARE_AUDIT.md` và `DRIVER_PORTING_GUIDE.md` §8.

Tài liệu này mô tả **cách tính năng Wi-Fi hoạt động** trong NovaLinux trên
Redmi Note 7 Pro (SM6150 / Snapdragon 675): từ chuỗi khởi động trong
initramfs, giao thức WLFW trên QRTR, driver `icnss`/`qcacld`, tới
`wpa_supplicant` và phần UI trong launcher.

Trạng thái:

- Stack firmware + driver + supplicant đã bring-up được trên máy thật.
- UI quét/nối/lưu mật khẩu đã được build và kiểm tra bằng ảnh preview trên
  host; **kiểm thử live end-to-end của luồng UI cần chạy lại checklist ở §10**
  sau khi điện thoại kết nối USB ổn định.
- Tài liệu mô tả hành vi đã quan sát, không mô tả tính năng chưa có.

## 1. Tóm tắt

Một câu: launcher gọi `wpa_cli`/`wpa_supplicant`, supplicant nói chuyện với
driver `qcacld` qua nl80211; `qcacld` dựa vào `icnss` để nói chuyện với
firmware WLAN (WCSS) qua dịch vụ **WLFW** trên **QRTR**; firmware chỉ boot
sau khi modem được PIL-boot và một client riêng tải **BDF** + báo
**calibration** qua WLFW.

Ba lớp cần phân biệt:

| Lớp | Thành phần | Nhiệm vụ |
|---|---|---|
| UI | `nova-launcher` | Quét AP, hiện trạng thái, nhận mật khẩu, gọi script nối mạng |
| Userland mạng | `wpa_supplicant`, `wpa_cli`, `iw`, `udhcpc` | Chọn mạng, WPA2-PSK, DHCP |
| Kernel/firmware | `qcacld`, `icnss`, WLFW/WCSS, modem PIL | Điều khiển phần cứng WLAN, tải firmware/BDF/cal |

## 2. Kiến trúc

```
┌──────────────────────────── launcher (DRM/KMS) ───────────────────────────┐
│ SCR_WIFI: quét / chọn AP / nhập mật khẩu / toast kết quả                   │
│ wifi_refresh(): iw dev wlan0 link + ioctl IP                               │
└───────────────┬───────────────────────────────────────────┬────────────────┘
                │ start_task(TASK_SCAN)                    │ start_task(TASK_WIFI)
                │ wpa_cli scan / scan_results              │ /usr/bin/wifi-join
                ▼                                           ▼
        /sbin/wpa_cli ──────────────► wpa_supplicant (nl80211, /var/run/wpa_supplicant)
                                             │
                                             ▼
                                   qcacld-3.0 (driver)
                                             │
                                             ▼
                                   icnss (platform/QMI)
                                             │  WLFW QMI (svc 0x45)
                                             ▼
                                   QRTR (AF_QIPCRTR, node 0)
                                             │
                              qrtr-ns (relay namespace) + rmtfs + tqftpserv + pd-mapper
                                             │
                                             ▼
                                   modem / WCSS firmware
```

Chuỗi khởi động (do `rootfs-overlay/init` gọi `wifi-up.sh`):

```
init
 └─ (sleep 2) wifi-up.sh
     ├─ symlink phân vùng QRTR + firmware modem
     ├─ tắt restart tự động của subsystem (workaround)
     ├─ qrtr-ns, rmtfs, tqftpserv, pd-mapper
     ├─ open /dev/subsys_modem  → PIL boot modem (giữ fd)
     ├─ chờ QRTR server svc=69 inst=1 node=0
     ├─ wlfwprobe ... bdf  → tải bdwlan.bin + CAL_REPORT
     ├─ echo ON > /dev/wlan → qcacld load, icnss probe
     ├─ chờ /sys/class/net/wlan0, ip link set wlan0 up
     └─ wpa_supplicant với /opt/wifi/wpa_supplicant.conf
         └─ nếu có mạng lưu sẵn: chờ COMPLETED, chạy udhcpc
```

## 3. Thành phần và đường dẫn

### 3.1 Kernel

| Mục | Giá trị |
|---|---|
| Driver WLAN | `drivers/staging/qcacld-3.0` (`CONFIG_QCA_CLD_WLAN=y`) |
| Bus/QMI platform | `drivers/soc/qcom/icnss.c` (`CONFIG_ICNSS=y`, `CONFIG_ICNSS_QMI=y`) |
| QRTR | `CONFIG_QRTR=y`, `CONFIG_QRTR_NODE_ID=1`, `CONFIG_QRTR_SMD=y` |
| Hạ tầng phụ | `CONFIG_CNSS_UTILS=y`, `CONFIG_CNSS_GENL=y`, `CONFIG_WCNSS_MEM_PRE_ALLOC=y` |
| Log | `dmesg` (icnss/qcacld), `/proc/wlan` |

### 3.2 Firmware và cấu hình (từ dump stock)

Nguồn build: `/mnt/d/os-system/Homo-OS/out/stock-firmware`.

| File runtime | Vai trò |
|---|---|
| `/lib/firmware/wlanmdsp.mbn` | Firmware WLAN/WCSS (khoảng 3.7 MB) |
| `/lib/firmware/bdwlan.bin`, `bdwlan.b0b`…`b38` | Board data (BDF), bản dùng để tải là `bdwlan.bin` (26.328 byte trong dump hiện tại) |
| `/lib/firmware/wlan/qca_cld/WCNSS_qcom_cfg.ini` | Cấu hình qcacld |
| `/etc/wifi/WCNSS_qcom_cfg.ini`, `/vendor/etc/wifi/…` | Bản sao cho các đường tìm kiếm khác |
| `/lib/firmware/regulatory.db`, `.p7s` | Cơ sở dữ liệu regulatory của wireless-regdb |

`make_rootfs.sh` tạo symlink `/vendor/firmware -> ../lib/firmware` để
`firmware_class.path=/vendor/firmware` tìm thấy các file trên.

### 3.3 Userland trong initramfs

| Đường dẫn | Nguồn / vai trò |
|---|---|
| `/usr/bin/qrtr-ns` | QRTR name service, log `/tmp/qrtr-ns.log` |
| `/usr/bin/rmtfs` | Remote file system cho modem, dùng `/dev/qcom_rmtfs_uio1` |
| `/usr/bin/tqftpserv` | QMI TFTP server cấp firmware cho modem |
| `/usr/bin/pd-mapper` | Protection-domain mapper |
| `/usr/bin/wlfwprobe` | Client WLFW chẩn đoán: BDF + calibration |
| `/usr/bin/wifi-up.sh` | Script bring-up Wi-Fi lúc boot |
| `/usr/bin/wifi-join` | Nối một mạng + DHCP + lưu cấu hình |
| `/sbin/wpa_supplicant` | Supplicant 2.12.2, backend `nl80211` |
| `/sbin/wpa_cli`, `/sbin/wpa_passphrase` | Điều khiển và băm PSK |
| `/usr/sbin/iw` | Đọc link/SSID/signal |
| `/sbin/udhcpc` | DHCP client (busybox) |
| `/etc/wpa_supplicant.conf` | Cấu hình mặc định, `update_config=1` |
| `/opt/wifi/wpa_supplicant.conf` | Cấu hình bền vững trên userdata (ưu tiên) |

Thư viện kèm theo: `libnl-3`, `libnl-genl-3`, `libdbus-1`, `libpcsclite`,
`libssl`, `libcrypto`.

### 3.4 Phân vùng modem ở đường dẫn chuẩn

`rmtfs` và modem firmware tra cứu theo label, nên `wifi-up.sh` tạo symlink
cố định cho thiết bị violet:

| Label | Thiết bị |
|---|---|
| `modemst1` | `/dev/mmcblk0p64` |
| `modemst2` | `/dev/mmcblk0p65` |
| `fsc` | `/dev/mmcblk0p14` |
| `fsg` | `/dev/mmcblk0p62` |

Phân vùng `modem` (vfat, ro) được init mount tại `/modem`; các file
`/modem/image/modem.*` được symlink vào `/lib/firmware/`, và
`/modem/image` được symlink thành `/lib/firmware/image` để modem PR/firmware
tìm thấy.

## 4. Chuỗi khởi động chi tiết (`wifi-up.sh`)

`init` mount `userdata` vào `/opt`, mount `modem` vào `/modem`, rồi chạy
`( sleep 2; /usr/bin/wifi-up.sh ) &`. Toàn bộ output của script đi vào
`/tmp/wifi-up.log`; log của từng dịch vụ nằm ở `/tmp/qrtr-ns.log`,
`/tmp/rmtfs.log`, `/tmp/tqftp.log`, `/tmp/pd-mapper.log`.

### Bước 0 — Chuẩn bị đường dẫn

```sh
ln -sf /dev/mmcblk0p64 /dev/disk/by-partlabel/modemst1
ln -sf /dev/mmcblk0p65 /dev/disk/by-partlabel/modemst2
ln -sf /dev/mmcblk0p14 /dev/disk/by-partlabel/fsc
ln -sf /dev/mmcblk0p62 /dev/disk/by-partlabel/fsg
ln -sf /dev/uio0 /dev/qcom_rmtfs_uio1
ln -sf /modem/image /lib/firmware/image
ln -sf /modem/image/modem_pr /lib/firmware/modem_pr
```

- `rmtfs` mở shared memory của modem qua UIO; tên `qcom_rmtfs_uio1` là tên
  driver kỳ vọng.
- `modem_pr` là bảng phân vùng/protection-domain mà modem đọc khi boot.

### Bước 1 — Vô hiệu hoá restart tự động (workaround)

```sh
echo 2559172333 > /sys/module/subsystem_restart/parameters/disable_restart_work
echo RELATED > /sys/devices/platform/soc/4080000.qcom,mss/subsys1/restart_level
echo RELATED > /sys/devices/platform/soc/62400000.qcom,lpass/subsys0/restart_level
```

Mục đích: khi modem/lpass gặp lỗi, subsystem restart không kéo theo reboot
toàn hệ thống. Đây là workaround của NovaLinux, không phải cấu hình chuẩn
của Android; đổi các giá trị này có thể làm máy reboot khi firmware lỗi.

### Bước 2 — Dịch vụ QRTR

```sh
/usr/bin/qrtr-ns >/tmp/qrtr-ns.log 2>&1 &
/usr/bin/rmtfs -P -v >/tmp/rmtfs.log 2>&1 &
/usr/bin/tqftpserv -d >/tmp/tqftp.log 2>&1 &
/usr/bin/pd-mapper >/tmp/pd-mapper.log 2>&1 &
sleep 1
```

| Dịch vụ | Vai trò trong chuỗi Wi-Fi |
|---|---|
| `qrtr-ns` | Namespace server: giữ bảng service/port, relay gói giữa các node QRTR (local node 1 ↔ modem node 0) |
| `rmtfs` | Cấp file hệ thống modem (modemst1/2, fsc, fsg) qua QMI RFS |
| `tqftpserv` | Cấp file firmware cho modem qua QMI TFTP (modem xin `modem.*`, `adsp.*`…) |
| `pd-mapper` | Trả lời ánh xạ protection domain → file firmware |

Nếu thiếu bất kỳ dịch vụ nào, modem có thể boot nhưng không lên đủ dịch vụ
WLFW, hoặc firmware WLAN không tải được BDF.

### Bước 3 — PIL boot modem

```sh
( exec 3</dev/subsys_modem; exec sleep 999999999 ) &
```

Mở `/dev/subsys_modem` là thao tác kích hoạt PIL (Peripheral Image Loader)
boot modem. Tiến trình con **giữ fd mở vĩnh viễn** vì subsystem sẽ shutdown
khi client cuối cùng đóng fd. Script chờ tối đa 30 s cho node này xuất hiện.

Modem boot kéo theo WCSS/WLAN firmware; sau đó dịch vụ WLFW mới đăng ký với
QRTR.

### Bước 4 — Chờ dịch vụ WLFW

```sh
PORT=$(sed -n 's/^server svc=69 inst=1 node=0 port=\([0-9]*\)$/\1/p' \
       /tmp/qrtr-ns.log | tail -1)
```

Vòng lặp tối đa 120 s. Dòng log cần thấy:

```
server svc=69 inst=1 node=0 port=<N>
```

- `svc=69` (`0x45`) là dịch vụ WLFW (trong bảng tên của `qrtr-lookup` nó
  được gọi là "ATH10k WLAN firmware service").
- `node=0` là modem; node local là 1.
- `port=<N>` là cổng động, phải dùng đúng port này để gửi QMI.

Có thể kiểm tra độc lập bằng `qrtr-lookup 69` (xem §10).

### Bước 5 — Tải BDF và báo calibration

```sh
/usr/bin/wlfwprobe 0 "$PORT" bdf 15 /modem/image/bdwlan.bin 0x4e4f5641
```

Đây là mấu chốt khiến Wi-Fi hoạt động. Client này:

1. Đăng ký nhận indication (`IND_REGISTER`).
2. Gửi `bdwlan.bin` theo từng segment (tối đa 6144 byte).
3. Gửi `CAL_REPORT` để báo calibration hoàn tất.
4. Chờ tối đa 15 s để in các indication (`FW_READY`, `MSA_READY`, …).

Client ID `0x4e4f5641` ("NOVA" khi đọc big-endian) **khác** client ID mà
`icnss` dùng (`0x4b4e454c`). Nhờ vậy hai client không đè nhau trong bảng
đăng ký của WLFW.

Chi tiết giao thức ở §5.

### Bước 6 — Load driver qcacld

```sh
echo ON > /dev/wlan
echo "echo ON rc=$?"
```

`/dev/wlan` là điểm vào của `hdd_driver_load`: nó gọi `pld_init`, đăng ký
`icnss` driver; `icnss` probe khi firmware báo `FW_READY`.

Hành vi đã quan sát: lệnh có thể trả `EINVAL` (rc=22) sau khoảng 20 s dù
driver vẫn load thành công. Vì vậy script **không** coi rc khác 0 là thất
bại; nó tiếp tục chờ `wlan0`.

### Bước 7 — Chờ `wlan0` và bật interface

```sh
while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt 120 ]; do sleep 1; done
ip link set wlan0 up
```

- Tối đa 120 s.
- qcacld có cơ chế **psoc idle shutdown**: nếu netdev không được up sau khi
  load khoảng 11 s, driver có thể shutdown psoc. Script up interface ngay
  khi `wlan0` xuất hiện để tránh (hoặc buộc re-init nếu đã idle).

### Bước 8 — Chạy supplicant

```sh
mkdir -p /var/run/wpa_supplicant
CONF=/etc/wpa_supplicant.conf
if [ -d /opt ]; then
    mkdir -p /opt/wifi
    [ -f /opt/wifi/wpa_supplicant.conf ] || cp "$CONF" /opt/wifi/wpa_supplicant.conf
    [ -f /opt/wifi/wpa_supplicant.conf ] && CONF=/opt/wifi/wpa_supplicant.conf
fi
[ -e "$CONF" ] && wpa_supplicant -B -D nl80211 -i wlan0 -c "$CONF"
```

- `-B` chạy nền; `-D nl80211` dùng driver interface hiện đại (không dùng
  wext).
- Control socket nằm trong `/var/run/wpa_supplicant` (theo
  `ctrl_interface=` trong config).
- Nếu userdata mount được, cấu hình bền vững nằm ở
  `/opt/wifi/wpa_supplicant.conf`; lần đầu được copy từ `/etc`.
- Nếu `/opt` không mount, supplicant dùng `/etc/wpa_supplicant.conf`; mọi
  thay đổi không sống qua reboot.

### Bước 9 — Auto-connect và DHCP

```sh
while [ $i -lt 20 ]; do
    S=$(wpa_cli -i wlan0 status | sed -n 's/^wpa_state=//p')
    [ "$S" = COMPLETED ] && break
    sleep 1
done
[ "$S" = COMPLETED ] && udhcpc -i wlan0 -n -q -t 8 -T 2
```

- Các mạng đã lưu trong config tự reconnect khi supplicant khởi động.
- Chờ tối đa 20 s cho `wpa_state=COMPLETED`.
- `udhcpc -n -q -t 8 -T 2`: 8 lần thử, timeout 2 s mỗi lần, thoát nếu thất
  bại (không chạy mãi).
- Nếu không có mạng lưu sẵn, bước này bỏ qua; người dùng nối qua UI.

### Tóm tắt thời gian

| Giai đoạn | Giới hạn |
|---|---|
| Chờ `/dev/subsys_modem` | 30 s |
| Chờ WLFW service | 120 s |
| `wlfwprobe` chờ indication sau BDF | 15 s |
| `echo ON` (quan sát) | ~20 s rồi trả EINVAL |
| Chờ `wlan0` | 120 s |
| Chờ supplicant `COMPLETED` khi boot | 20 s |

Thời gian thực tế phụ thuộc modem/firmware; log là nguồn sự thật. Nếu một
bước chờ hết hạn, script vẫn đi tiếp và ghi rc; không tự reboot.

## 5. WLFW trên QRTR

### 5.1 QRTR là gì và vì sao cần

QRTR (`AF_QIPCRTR`, family 42) là transport RPC nội bộ Qualcomm. Modem và
các subsystem khác đăng ký **service → port** với một namespace server
(`qrtr-ns`); client mở socket QRTR, `connect()` tới `(node, port)` rồi gửi
QMI message.

Trong NovaLinux:

- Kernel có `CONFIG_QRTR=y` và SMD transport (`CONFIG_QRTR_SMD=y`), node
  local = **1**.
- Modem là node **0**.
- `qrtr-ns` log mỗi server mới. Dòng quan trọng:
  `server svc=69 inst=1 node=0 port=N`.
- Có thể liệt kê bằng `qrtr-lookup` (dùng `QRTR_PORT_CTRL = 0xfffffffe`,
  broadcast node `0xffffffff`). Binary có trong `out/qrtr-lookup` nhưng
  `make_rootfs.sh` **không cài mặc định**; copy thủ công nếu muốn dùng trên
  máy.

Các control message QRTR (`NEW_SERVER`, `DEL_SERVER`, `NEW_LOOKUP`, …) do
`qrtr-ns` xử lý; ứng dụng chỉ cần biết service/port.

### 5.2 Định dạng gói QMI dùng trong WLFW

Mọi message trong `wlfwprobe.c` dùng header 7 byte, little-endian:

```
offset 0: u8  type        (0 = request, 2 = response, 4 = indication)
offset 1: u16 txn_id
offset 3: u16 msg_id
offset 5: u16 payload_len
offset 7: payload = danh sách TLV
```

TLV:

```
u8  type
u16 length          (little-endian)
u8  value[length]   (không padding)
```

`transact()` gửi request, bỏ qua indication/khác `msg_id`, đọc response,
parse TLV `0x02` (`result`, `error`) và coi `result != 0` là thất bại.

### 5.3 Bảng message

| msg_id | Tên | Chiều | Mục đích |
|---|---|---|---|
| `0x20` | `IND_REGISTER` | host → FW | Đăng ký client + bật các indication |
| `0x21` | `FW_READY_IND` | FW → host | Firmware đã sẵn sàng |
| `0x24` | `CAP` | host → FW | Hỏi capability (chẩn đoán) |
| `0x25` | `BDF_DOWNLOAD` | host → FW | Tải một segment BDF |
| `0x26` | `CAL_REPORT` | host → FW | Báo calibration xong |
| `0x2B` | `MSA_READY_IND` | FW → host | MSA (memory shadow area) sẵn sàng |
| `0x2C` | `PIN_CONNECT_RESULT_IND` | FW → host | Kết quả PIN connect (không dùng) |
| `0x34` | `HOST_CAP` | host → FW | Hỏi host capability (chẩn đoán) |

`wlfwprobe` chỉ dùng `0x20`, `0x25`, `0x26` trong luồng boot; `cap` và
`hostcap` là mode chẩn đoán.

### 5.4 `IND_REGISTER`

Payload:

| TLV | Ý nghĩa | Giá trị dùng |
|---|---|---|
| `0x10` | `fw_ready_enable` | 1 |
| `0x13` | `msa_ready_enable` | 1 |
| `0x14` | `pin_connect_result_enable` | 1 |
| `0x15` | `client_id` | `0x4e4f5641` ("NOVA") |

Response/indication có thể chứa TLV `0x10` dài 8 byte: `fw_status` (u64).
Các bit đã quan sát:

| Bit | Ý nghĩa |
|---|---|
| `0x01` | Client đã đăng ký |
| `0x02` | `FW_READY` đã set |
| `0x04` | Cold-boot calibration đã xong |

Vì `icnss` cũng là client WLFW, dùng client ID riêng giúp `wlfwprobe` không
bị coi là trùng/đè đăng ký. Script dùng `0x4e4f5641`; mã nguồn mặc định của
`wlfwprobe` vẫn để `0x4b4e454c` nếu không truyền tham số cuối — luôn truyền
ID khi chạy trong chuỗi boot.

### 5.5 Tải BDF

`bdwlan.bin` được chia thành các segment tối đa **6144 byte**. Với file
26.328 byte hiện tại: 4 segment 6144 byte + 1 segment 1752 byte, segment
cuối có `end=1`.

Mỗi `BDF_DOWNLOAD` gồm:

| TLV | Độ dài | Giá trị |
|---|---|---|
| `0x01` | 1 | `1` (valid) |
| `0x10` | 4 | `file_id = 0` |
| `0x11` | 4 | `total_size` (u32) |
| `0x12` | 4 | `seg_id` (0-based) |
| `0x13` | `2 + chunk` | `u16 chunk_len` + dữ liệu |
| `0x14` | 1 | `end` (1 ở segment cuối) |

Sau khi tải hết, gửi `CAL_REPORT` (`0x26`) với TLV `0x01` dài 1 byte, giá
trị `0`. Đây là bước đánh thức/hoàn tất cold-boot calibration của WCSS.

Nếu một segment bị reject (`result != 0`), `wlfwprobe` in
`BDF seg N failed` và thoát; firmware WLAN sẽ không lên.

### 5.6 Indication và trạng thái

`recv_msg()` xử lý indication bất kỳ lúc nào:

- `0x21` (`FW_READY_IND`) đặt cờ `pending_fw_ready = 1`.
- In TLV để chẩn đoán, đặc biệt `0x10` (`fw_status`), `0x11` (board id).

Sau BDF/CAL, `wlfwprobe` chờ thêm 15 s để bắt indication. Trong chuỗi
boot, `icnss` mới là bên tiêu thụ chính `FW_READY`; việc `wlfwprobe` chờ
chỉ để log và đảm bảo firmware đã ổn định trước khi `echo ON`.

### 5.7 Vì sao cần client riêng thay vì để `icnss` tự làm

Trong bring-up, `icnss` không tự tải BDF/cal trước khi driver load; firmware
WCSS cần BDF + calibration để hoàn tất boot. `wlfwprobe` đóng vai trò
"người mở đường": tải BDF, báo cal, rồi `echo ON` mới load driver. Đây là
lý do script chạy `wlfwprobe` **trước** `echo ON > /dev/wlan`.

## 6. Driver `icnss` / `qcacld`

### 6.1 Trình tự load

1. `echo ON > /dev/wlan` → `hdd_driver_load()`.
2. `pld_init()` đăng ký platform driver; `icnss_register_driver()` đăng ký
   với bus `icnss`.
3. Khi `FW_READY` được set, `icnss` probe; nó cấp memory và hoàn tất cấu
   hình WCSS qua QMI. Firmware `wlanmdsp.mbn` do phía modem/WCSS nạp trong
   quá trình PIL boot (qua firmware/TFTP), không phải `icnss`
   `request_firmware`.
4. qcacld tạo netdev `wlan0`, đăng ký nl80211.
5. `ip link set wlan0 up` mở interface; supplicant có thể scan/associate.

### 6.2 Các hành vi đã quan sát

- **`echo ON` trả EINVAL sau ~20 s**: driver vẫn load; chỉ cần `wlan0` xuất
  hiện. Đừng thêm `|| exit` vào bước này.
- **Psoc idle shutdown**: nếu interface không được up, sau khoảng 11 s
  driver có thể shutdown psoc. `ip link set wlan0 up` sau đó sẽ kích hoạt
  restart/re-init đầy đủ; lần đầu có thể chậm.
- **MAC mặc định**: `cnss_utils` xin `wlan_mac.bin` qua `request_firmware`;
  nếu không có, log có thể hiện timeout `-110` và driver dùng MAC mặc định
  `00:0a:f5:ac:db:c6`. Muốn MAC riêng cần cung cấp `wlan_mac.bin` đúng định
  dạng (không có trong initramfs hiện tại).
- **SSR**: restart tự động của `mss`/`lpass` bị hạ mức trong `wifi-up.sh`;
  lỗi firmware hiếm khi reboot máy, nhưng cũng không tự phục hồi.
- **Log**: `dmesg | grep -i -E 'icnss|wlan|qcacld|wlfw'`; `/proc/wlan`.

### 6.3 Vì sao phải PIL-boot modem

WLAN firmware (WCSS) nằm trong subsystem modem; không mở
`/dev/subsys_modem` thì modem không boot, WLFW không đăng ký, `icnss` không
bao giờ thấy `FW_READY`, và `wlan0` không xuất hiện. Giữ fd mở là điều kiện
sống còn: đóng fd cuối cùng sẽ shutdown modem.

## 7. Userland: `wpa_supplicant` và `wifi-join`

### 7.1 Cấu hình supplicant

`/etc/wpa_supplicant.conf`:

```
ctrl_interface=/var/run/wpa_supplicant
update_config=1
```

- `ctrl_interface` tạo socket điều khiển cho `wpa_cli` (quyền root).
- `update_config=1` cho phép `save_config` ghi các network block trở lại
  file đang dùng.
- Không khai báo `country=`; regulatory.db được cài sẵn. Nếu cần giới hạn
  kênh theo quốc gia, thêm cấu hình tương ứng và kiểm tra lại.

### 7.2 `wifi-join <ssid> <password|->`

Script in đúng một dòng kết quả:

- `WIFI-OK <ip>` — đã associate và DHCP thành công.
- `WIFI-OK no-ip` — đã associate nhưng không lấy được lease.
- `WIFI-FAIL <reason>` — lỗi; reason là `no-ssid`, `bad-ssid`,
  `supplicant`, `add-network`, `ssid`, `psk`, `select`, hoặc
  `state=<wpa_state>`.

Thuật toán:

| Bước | Việc làm |
|---|---|
| 1 | Kiểm tra SSID không rỗng, không chứa `"` hoặc `\` |
| 2 | Đọc `status`; nếu `wpa_state=COMPLETED` và `ssid` trùng yêu cầu: **fast path** — dùng IPv4 hiện có, chỉ chạy `udhcpc` khi chưa có lease, in `WIFI-OK`, thoát |
| 3 | `list_networks` + `get_network <id> ssid` để tìm network đã có |
| 4 | Nếu chưa có: `add_network` (đánh dấu `NEW=1`) |
| 5 | `set_network <id> ssid "\"<ssid>\""` |
| 6 | Chỉ ghi credential khi `NEW=1` hoặc caller truyền mật khẩu; mạng lưu sẵn giữ nguyên key. Open (`-`/rỗng): `key_mgmt NONE`; có mật khẩu: `wpa_passphrase` → **hex PSK**, đặt `key_mgmt WPA-PSK` + `psk <hex>` |
| 7 | Nếu network đã được chọn (`id` trong `status` trùng): `reassociate`; ngược lại `select_network <id>` |
| 8 | Poll `status` bằng `usleep 200000` (fallback `sleep 1`), tối đa 100 lần (~20 s) chờ `wpa_state=COMPLETED` |
| 9 | Thất bại: nếu là network mới thì `remove_network`; luôn `save_config`; in `WIFI-FAIL` |
| 10 | Thành công: `udhcpc` chỉ khi chưa có IPv4; `save_config`; đọc IPv4; in `WIFI-OK` |

Điểm quan trọng:

- Mật khẩu **plaintext không bao giờ được truyền trực tiếp cho
  `wpa_cli`**; `wpa_passphrase` băm thành 64 ký tự hex, chỉ hex được đặt
  vào `psk`.
- Tuy vậy, plaintext vẫn nằm trong argv của `wifi-join` (trong suốt thời
  gian chờ nối, tối đa khoảng 20 s) và của `wpa_passphrase` (rất ngắn). Đây
  là hạn chế đã biết, xem §9.
- Nếu mạng đã tồn tại và nối thất bại, script **giữ** network block cũ và
  lưu lại; nếu là mạng mới thì xoá để không để rác.
- **Nối lại nhanh**: ba nhánh tránh quét lại toàn dải kênh và bắt tay
  4-way lần nữa — (a) đã `COMPLETED` đúng SSID thì trả ngay, (b) mạng đã
  có trong config thì không ghi lại credential, (c) network đã được chọn
  thì `reassociate` thay vì `select_network`. Chỉ khi đổi mạng khác
  hoặc tham gia lần đầu mới phát sinh quét đầy đủ (~vài giây).
- Reconnect vào **cùng mạng** không cần nhập lại mật khẩu: `wifi-join`
  giữ key đã lưu, và UI chỉ mở sheet mật khẩu cho AP chưa lưu.
- `WIFI-OK no-ip` vẫn là thành công ở mức liên kết; UI sẽ hiện
  `No IP address`.
- Supplicant state thường gặp khi lỗi: `SCANNING`, `ASSOCIATING`,
  `4WAY_HANDSHAKE`, `DISCONNECTED`. `4WAY_HANDSHAKE` thường là sai mật
  khẩu.

### 7.3 Lưu cấu hình và tự nối lại

- Script chạy `save_config` sau mỗi lần nối (thành công hoặc thất bại).
- Vì supplicant được khởi động với `-c /opt/wifi/wpa_supplicant.conf` (khi
  userdata mount được), `save_config` ghi vào file này.
- Network block do supplicant ghi có dạng:

```
network={
	ssid="Ten Mang"
	psk=0123456789abcdef...   # 64 hex
	key_mgmt=WPA-PSK
}
```

- Lần boot sau, `wifi-up.sh` khởi động supplicant với file này; supplicant
  tự chọn mạng đã lưu và script chờ `COMPLETED` rồi chạy DHCP.
- Nếu `/opt` không mount, mọi thay đổi chỉ nằm trong initramfs và mất khi
  reboot.

### 7.4 DHCP

`udhcpc` (busybox) nhận lease, đặt IPv4 và route mặc định. Nếu AP không có
DHCP, interface vẫn `COMPLETED` nhưng không có IP. Trong trường hợp đó:

- `wifi-join` trả `WIFI-OK no-ip`.
- UI hiện thẻ `No IP address` màu cảnh báo.
- Có thể tự đặt IP tĩnh bằng `ip addr add ... dev wlan0` nếu cần.

## 8. Tích hợp trong launcher

Mã nguồn: `tools/launcher/launcher.c` (màn hình Wi-Fi nằm trong cùng file,
không có module riêng).

### 8.1 Trạng thái và dữ liệu

| Biến | Ý nghĩa |
|---|---|
| `wifi_avail` | Có ít nhất một `wlan0..wlan3` trong `/sys/class/net` (kể cả đang down) |
| `st_wifi` | Interface WLAN đang `operstate=up` |
| `wifi_link` | `iw dev wlan0 link` báo `Connected to` |
| `wifi_ssid`, `wifi_ip`, `wifi_sig` | SSID, IPv4, dBm hiện tại |
| `wnets[]`, `nwnets` | Kết quả quét đã lọc/sắp xếp (tối đa 32); `wnets[i].saved` đánh dấu mạng đã có trong `wpa_supplicant.conf` |
| `wnet_sel`, `wifi_off` | AP đang chọn trong sheet mật khẩu; offset cuộn |
| `kb_mode` | `0` lọc app, `1` nhập mật khẩu Wi-Fi |

### 8.2 `wifi_refresh()`

Chạy định kỳ khi launcher lấy thông tin trạng thái (`sample_info()`):

1. Đọc IPv4 của `wlan0` bằng `ioctl(SIOCGIFADDR)` (rẻ, mỗi lần gọi).
2. Tối đa **một lần mỗi giây** (vì phải fork `iw`): chạy
   `iw dev wlan0 link`, parse:
   - `Connected to` → `wifi_link = 1`
   - `SSID: ...` → `wifi_ssid`
   - `signal: -NN dBm` → `wifi_sig`

Không dùng `wpa_cli status` trong vòng lặp để tránh phụ thuộc socket
supplicant và chi phí; `iw` đọc thẳng nl80211.

Nếu `wlan0` không tồn tại (`wifi_avail = 0`), UI hiện `Hardware unavailable`
và mọi thao tác quét/nối bị chặn bằng toast.

### 8.3 Quét

`wifi_scan()` chạy nền qua `start_task()`:

```sh
/sbin/wpa_cli -i wlan0 scan >/dev/null 2>&1
sleep 4
/sbin/wpa_cli -i wlan0 scan_results > /tmp/wifi-scan 2>&1
echo SCAN-OK
```

- Màn hình chuyển sang `SCR_BUSY` với tiêu đề "Scanning Wi-Fi networks".
- Sau khi task xong, `wifi_parse_scan()` đọc `/tmp/wifi-scan`.
- `scan_results` có các cột tab: `bssid  frequency  signal  flags  ssid`.
- Bỏ dòng header, bỏ SSID rỗng, gộp trùng SSID (giữ BSSID mạnh nhất),
  sắp xếp giảm dần theo dBm, tối đa 32 mạng.
- `wifi_mark_saved()` đọc `ssid="..."` từ `/opt/wifi/wpa_supplicant.conf`
  (rồi `/etc/wpa_supplicant.conf`) và gắn cờ `saved` cho các AP đã lưu.
- `wifi_seen = 0` buộc `wifi_refresh()` cập nhật ngay, rồi quay lại
  `SCR_WIFI`.

### 8.4 Hiển thị

**Thẻ trạng thái** (cao 64 dp):

| Điều kiện | Dòng chính | Màu | Dòng phụ |
|---|---|---|---|
| `!wifi_avail` | Hardware unavailable | danger | `wlan0 is not present` |
| `wifi_link && wifi_ip[0]` | Connected | accent | `SSID   IP` |
| `wifi_link && !wifi_ip[0]` | No IP address | warn | SSID |
| còn lại | Not connected | dim | `Tap a network to join` |

Nếu đang có link, vẽ 4 vạch sóng theo ngưỡng `-50/-60/-70 dBm`.

**Danh sách AP**: mỗi dòng 48 dp, hiện SSID, `Open`/`Secured`, `2.4 GHz`
hoặc `5 GHz`, dBm, vạch sóng. AP đang kết nối có viền và chữ accent. Danh
sách giới hạn theo chiều cao; vuốt dọc để cuộn (`wifi_off`).

**Sheet mật khẩu**: khi `kb_open` và `kb_mode=1`, nền tối phủ vùng trên bàn
phím, panel `JOIN NETWORK` cao 136 dp hiện SSID, ô mật khẩu mask `*` (tối
đa 24 dấu + `_`), gợi ý "Enter connects, Hide cancels", và bàn phím ảo.

### 8.5 Tương tác

| Hành động | Kết quả |
|---|---|
| Mở từ Control Center (tile W) hoặc Settings → Wi-Fi | `wifi_open()`: hiện ngay danh sách cache (`/tmp/wifi-scan`) nếu có; chỉ chạy quét khi chưa có kết quả |
| Chạm AP open | `wifi_connect(i, NULL)` |
| Chạm AP WEP-only | Toast `WEP networks are not supported` |
| Chạm AP bảo mật đã lưu (`saved`) | Nối ngay `wifi_connect(i, NULL)`, không hỏi mật khẩu |
| Chạm AP bảo mật chưa lưu | Mở sheet, `kb_mode=1`, xoá text cũ |
| Enter trong sheet | `wifi_commit()`: độ dài 8–63, nếu sai toast và giữ sheet |
| Hide/Back | Đóng bàn phím, không nối |
| Nút Scan | Quét lại |
| Nút Back trên title bar | Về Home space 2 |

`wifi_connect()`:

- Từ chối SSID chứa `"` hoặc `\` (không thể escape an toàn).
- Escape SSID/mật khẩu bằng `shq()` (single-quote, `'\''` cho dấu nháy).
- Chạy `/usr/bin/wifi-join '<ssid>' '<pass|->'` dạng `TASK_WIFI`, tiêu đề
  "Connecting to Wi-Fi", label là SSID.
- Khi xong: toast `Connected to <SSID>` nếu log có `WIFI-OK`, ngược lại
  `Could not join <SSID>`; quay lại `SCR_WIFI`.

Lưu ý: toast chỉ phân biệt `WIFI-OK`; trường hợp `no-ip` vẫn báo
"Connected", nhưng thẻ trạng thái hiện `No IP address`.

### 8.6 Chỉ báo ngoài màn hình Wi-Fi

- **Status bar**: icon Wi-Fi
  - viền mờ nếu không có hardware hoặc interface down;
  - chữ trắng nếu interface up nhưng chưa có IP;
  - accent nếu có link **và** có IP.
- **Home dashboard**: thêm `Wi-Fi <SSID>` khi có link; màu sky nếu USB up
  hoặc Wi-Fi link.
- **Control Center**:
  - tile W sáng khi `wifi_avail && wifi_link && wifi_ssid[0]`;
  - chạm tile luôn mở màn hình chọn mạng (không bật/tắt radio);
  - dòng trạng thái `WLAN <SSID>`, `WLAN no address`, `WLAN not connected`
    hoặc `WLAN unavailable`.
- **Settings**: mục Wi-Fi mở cùng màn hình chọn mạng.

### 8.7 Debug và preview

- Giao diện debug `/opt/state/debug` hỗ trợ `tap`, `swipe`, `text`, `key`,
  `launch`, `want_frame` → `frame.ppm`; có thể điều khiển màn hình Wi-Fi
  mà không cần chạm thật.
- `tools/launcher/preview.c` seed dữ liệu Wi-Fi giả và xuất
  `wifi.ppm`, `wifi_password.ppm` để kiểm tra layout trên host.

## 9. Bảo mật

- Hỗ trợ **open** và **WPA2-PSK**. WEP bị từ chối; WPA3/SAE và enterprise
  (EAP) chưa được xử lý riêng — UI chỉ chọn `key_mgmt NONE` hoặc
  `WPA-PSK`.
- SSID chứa `"` hoặc `\` bị từ chối ở cả UI và script để tránh lỗi parse.
- Mật khẩu được escape khi đưa vào shell; `wpa_passphrase` nhận plaintext,
  nhưng chỉ **hex PSK** được đặt vào supplicant. Plaintext có thể nhìn thấy
  trong argv của `wifi-join` (tối đa khoảng 20 s) và `wpa_passphrase` (rất
  ngắn) bằng `ps` nếu có quyền; không ghi vào log hay file cấu hình.
- File `/opt/wifi/wpa_supplicant.conf` chứa PSK dạng hex và cần được bảo vệ
  như bí mật. Control socket `/var/run/wpa_supplicant` chỉ dành cho root.
- `wpa_supplicant` chạy bằng root và điều khiển nl80211 trực tiếp; không có
  daemon mạng nào lắng nghe trên Wi-Fi.
- Không có cơ chế lưu mật khẩu trong launcher; mật khẩu chỉ nằm trong bộ nhớ
  UI cho tới khi gọi `wifi-join`.

## 10. Build, kiểm chứng và vận hành

### 10.1 Build

`build/make_rootfs.sh`:

- Copy firmware từ `/mnt/d/os-system/Homo-OS/out/stock-firmware`; nếu thiếu
  thư mục này, script chỉ cảnh báo và ảnh sẽ không có Wi-Fi.
- Strip CRLF cho `wifi-up.sh`, `wifi-join`, `wpa_supplicant.conf` và các
  file `.ini`.
- Cài `qrtr-ns`, `rmtfs`, `tqftpserv`, `pd-mapper`, `wlfwprobe` từ `out/`.
- Cài `wpa_supplicant`, `wpa_cli`, `wpa_passphrase`, `iw` và các thư viện
  từ `/root/build/wlan-pkgs/wproot`.
- Cài `regulatory.db` + `.p7s`.
- Kiểm tra executable của một số file thiết yếu (launcher, `wifi-up.sh`,
  `wifi-join`, `wlfwprobe`, `wpa_supplicant`, `iw`) trước khi đóng gói.

Sau khi build, kiểm tra nhanh trong rootfs (WSL):

```sh
RF=/root/build/rootfs
ls -l $RF/usr/bin/{wifi-up.sh,wifi-join,wlfwprobe,qrtr-ns,rmtfs,tqftpserv,pd-mapper}
ls -l $RF/sbin/{wpa_supplicant,wpa_cli,wpa_passphrase}
ls -l $RF/lib/firmware/{wlanmdsp.mbn,bdwlan.bin,regulatory.db}
```

### 10.2 Kiểm chứng trên máy (theo thứ tự)

**A. Stack khởi động**

```sh
cat /tmp/wifi-up.log
```

Cần thấy các dòng:

```
wlfw port: <N>
BDF ... seg 0 sent ...   (và các segment, segment cuối ", end")
CAL_REPORT
wlan0 up rc=0
wpa_supplicant rc=0 conf=/opt/wifi/wpa_supplicant.conf
udhcpc rc=0            (nếu có mạng lưu sẵn)
```

**B. QRTR/WLFW**

Cách chắc chắn nhất là đọc log namespace:

```sh
cat /tmp/qrtr-ns.log | grep 'server svc=69'
```

Kỳ vọng: `server svc=69 inst=1 node=0 port=<N>`.

Nếu đã copy `out/qrtr-lookup` vào máy, có thể kiểm tra độc lập:

```sh
qrtr-lookup 69
```

Kỳ vọng một dòng service `69`, node `0`, port trùng log.

**C. Driver/interface**

```sh
ip -br link show wlan0
iw dev wlan0 info
cat /sys/class/net/wlan0/operstate
dmesg | grep -i -E 'icnss|qcacld|wlfw'
```

`wlan0` phải tồn tại; `operstate` là `up` nếu `ip link set ... up` thành
công. Lỗi `icnss`/firmware xuất hiện trong dmesg.

**D. Quét và nối mạng**

```sh
wpa_cli -i wlan0 scan
sleep 4
wpa_cli -i wlan0 scan_results
/usr/bin/wifi-join 'Ten Mang' 'matkhau123'
wpa_cli -i wlan0 status
ip -4 addr show wlan0
```

Kỳ vọng: `WIFI-OK <ip>`, `wpa_state=COMPLETED`, có `inet`.

**E. Lưu cấu hình**

```sh
cat /opt/wifi/wpa_supplicant.conf
```

Phải thấy `network={...}` với `ssid` và `psk` hex. Reboot (khi được phép)
và kiểm tra lại `/tmp/wifi-up.log` + `wpa_cli status` để xác nhận tự nối.

**F. UI**

- Mở Control Center → W, hoặc Settings → Wi-Fi.
- Kiểm tra thẻ trạng thái, danh sách AP, cuộn, toast khi quét.
- Chạm AP open → toast kết quả.
- Chạm AP bảo mật → nhập mật khẩu sai (8–63) → toast lỗi; nhập đúng →
  toast connected; kiểm tra IP trên thẻ.
- Kiểm tra status bar đổi màu, dashboard hiện SSID, Control Center W sáng.
- Chạy `tools/launcher/preview.c` để so layout `wifi.ppm` và
  `wifi_password.ppm`.

Lưu ý an toàn: mọi lần nạp `boot`/`recovery` phải có xác nhận rõ ràng, kèm
SHA-256 và đọc lại xác minh; không ghi `userdata` nếu không được yêu cầu.

### 10.3 Xử lý sự cố

| Triệu chứng | Kiểm tra | Nguyên nhân thường gặp | Cách xử lý |
|---|---|---|---|
| `wlfw port: none` | `/tmp/qrtr-ns.log`, `/dev/subsys_modem`, `/modem` | Thiếu dịch vụ QRTR, modem chưa PIL-boot, thiếu symlink firmware | Kiểm tra log từng dịch vụ; đảm bảo `/modem` mount; chạy lại script |
| Có port nhưng `BDF seg ... failed` | `ls -l /modem/image/bdwlan.bin`, log wlfw | Thiếu/sai BDF, service chưa sẵn sàng, client ID trùng | Chạy tay `wlfwprobe 0 PORT bdf 15 /modem/image/bdwlan.bin 0x4e4f5641` |
| `echo ON rc=22` | `ip link`, `dmesg` | Hành vi đã biết; driver vẫn load | Bỏ qua nếu `wlan0` xuất hiện |
| Không có `wlan0` sau 120 s | dmesg icnss/qcacld, log BDF/CAL | Firmware/BDF/cal chưa xong, thiếu `wlanmdsp.mbn`, probe lỗi | Sửa nguyên nhân trong dmesg; kiểm tra lại §4 bước 5–6 |
| `wlan0` biến mất sau ~11 s | dmesg psoc idle | Interface không được up kịp | `ip link set wlan0 up`; script đã cố up ngay |
| Quét rỗng | `ip link`, `wpa_cli status`, regulatory.db | Interface down, supplicant chưa chạy, lỗi driver/regulatory | Up interface; khởi động supplicant; xem dmesg |
| `WIFI-FAIL state=4WAY_HANDSHAKE` | `wpa_cli status`, `scan_results` | Sai mật khẩu, AP WPA3-only, tín hiệu yếu | Nhập lại; thử AP WPA2; quét lại |
| `WIFI-FAIL state=SCANNING` | `iw dev wlan0 link` | Chưa thấy AP/kênh, driver chưa ổn định | Thử lại sau vài giây; kiểm tra tín hiệu |
| `WIFI-OK no-ip` | `udhcpc -f -i wlan0`, cấu hình AP | AP không cấp DHCP | Bật DHCP trên AP; đặt IP tĩnh thủ công |
| MAC `00:0a:f5:ac:db:c6` | dmesg `request_firmware` | Thiếu `wlan_mac.bin` | Cung cấp file MAC đúng định dạng nếu cần |
| UI báo hardware unavailable | `ls /sys/class/net/wlan0` | Stack chưa lên hoặc `wlan0` chưa tồn tại | Chờ/khắc phục stack trước khi dùng UI |
| Mất SSH/USB sau khi nối Wi-Fi | `ip route`, `ip addr` | Route mặc định đổi sang Wi-Fi | Dùng IP USB trực tiếp; kiểm tra route nếu cần |

## 11. Hạn chế và hướng mở rộng

Đã biết:

- Không hỗ trợ WEP, WPA3/SAE, enterprise (EAP), hotspot, SSID ẩn (không có
  ô nhập SSID thủ công).
- Không có nút bật/tắt radio; tile W chỉ mở màn hình chọn mạng.
- UI giả định interface tên `wlan0`; `wifi_avail` chỉ kiểm tra sự tồn tại
  của `wlan0..wlan3`, còn link/IP vẫn đọc từ `wlan0`.
- Không có UI "quên mạng", đặt IP tĩnh, hay xem chi tiết BSSID/kênh.
- MAC mặc định nếu thiếu `wlan_mac.bin`.
- Driver/firmware có thể lỗi modem; SSR bị hạ mức nên không tự phục hồi.
- Việc nối Wi-Fi có thể thay đổi route mặc định; USB RNDIS vẫn là đường
  quản trị ưu tiên trong quá trình phát triển.
- Luồng UI mới được kiểm tra bằng preview/build; cần chạy checklist §10.2F
  trên máy thật khi USB ổn định.

Hướng mở rộng hợp lý:

- Thêm `wlan_mac.bin` để MAC ổn định.
- Hỗ trợ WPA3 bằng cách chọn `key_mgmt SAE` khi flags có `SAE`.
- Thêm UI quên mạng / đặt IP tĩnh.
- Thêm trạng thái "radio off" thực sự nếu driver hỗ trợ.
- Ghi log vòng đời kết nối (disconnect reason) để chẩn đoán.

## 12. Bản đồ mã nguồn

| File | Nội dung |
|---|---|
| `rootfs-overlay/init` | Gọi `wifi-up.sh` sau khi mount `/opt`, `/modem` |
| `rootfs-overlay/usr/bin/wifi-up.sh` | Toàn bộ chuỗi bring-up Wi-Fi lúc boot |
| `rootfs-overlay/usr/bin/wifi-join` | Nối mạng, DHCP, lưu cấu hình |
| `rootfs-overlay/etc/wpa_supplicant.conf` | Cấu hình supplicant mặc định |
| `build/make_rootfs.sh` | Copy firmware, cài binary/thư viện, strip CRLF |
| `out/wlfwprobe.c` | Client WLFW chẩn đoán + BDF/cal |
| `tools/launcher/launcher.c` | Màn hình Wi-Fi, quét, sheet mật khẩu, chỉ báo |
| `tools/launcher/preview.c` | Seed dữ liệu và xuất ảnh preview Wi-Fi |
| `docs/ui.md` | Quy ước UI và mô tả màn hình Wi-Fi |
| `docs/novalinux.md` | Tổng quan boot và hạn chế hệ thống |





