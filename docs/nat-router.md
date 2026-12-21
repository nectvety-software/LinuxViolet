# NAT Router — port ý tưởng esp32_nat_router sang Rust trên LinuxViolet

Mục tiêu là mô hình **router NAT** kiểu
[`martin-ger/esp32_nat_router`](https://github.com/martin-ger/esp32_nat_router)
nhưng chạy bằng **phần cứng thật của Redmi Note 7 Pro** theo OS NovaLinux,
không dùng ESP32.

## 1. Giới hạn phần cứng / OS (đọc trước)

- LinuxViolet hiện chỉ có **một Wi-Fi STA** (`wlan0` qua `wpa_supplicant`):
  tài liệu [wifi.md](wifi.md) và [HARDWARE_AUDIT.md](HARDWARE_AUDIT.md) ghi
  hotspot/SoftAP chưa hỗ trợ, chưa có `hostapd`, chưa test AP mode của
  qcacld/WCN3990.
- Kernel có `CONFIG_NETFILTER`, `CONFIG_NF_NAT`, `CONFIG_IP_NF_IPTABLES`,
  `CONFIG_IP_NF_NAT`, `CONFIG_BRIDGE`; **không có** `CONFIG_NF_TABLES`.
  Userspace trước đây không có `iptables`/`nft`; bản này thêm gói Alpine
  `iptables-legacy` + `libip4tc`/`libip6tc`/`libxtables`.
- ABI QEAPP mới nhất (v9) chỉ mở **TCP/UDP outbound** qua host broker
  (`qeaf_net.h`); module `.qeapp` không có listen/raw socket, không đổi được
  Wi-Fi interface, không chạy được netfilter/DHCP/DNS server. Vì vậy một
  `.qeapp` **không thể tự làm NAT router**.

## 2. Thiết kế đã triển khai

Chia hai tầng, đúng theo OS:

```text
wlan0 (Wi-Fi STA, upstream)  ──┐
                               ├─ nova-router daemon (Rust, root, 127.0.0.1:8099)
usb0 (USB RNDIS, downstream) ──┘      │   ip_forward + iptables-legacy MASQUERADE
                                      │   BusyBox udhcpd + lease parser
                                      ▼
                         QEAPP "NAT Router" (Rust, ABI v9)
                         ui.display + input.receive + net.internet
```

- **Downstream** dùng `usb0` — USB RNDIS gadget đã có sẵn trong OS
  (`usb-mode tether`, `192.168.42.1/24`, `udhcpd`), nên không cần SoftAP.
  Máy tính cắm USB vào điện thoại nhận DHCP `192.168.42.2..` và đi Internet
  qua Wi-Fi của điện thoại.
- **Upstream** là `wlan0` đang kết nối Wi-Fi như bình thường.
- **NAT** dùng `iptables-legacy` (bảng `nat` + `filter`) và
  `/proc/sys/net/ipv4/ip_forward=1`, khôi phục giá trị cũ khi STOP.
- **DHCP** dùng BusyBox `udhcpd` (cấu hình sinh từ `Config::render_udhcpd`,
  ghi `/run/udhcpd.conf`, lease `/run/udhcpd.leases`).
- **DNS**: `udhcpd` quảng bá DNS upstream lấy từ `/etc/resolv.conf` (fallback
  `1.1.1.1`); không chạy DNS server riêng.
- **Port forwarding**: rule DNAT + ACCEPT trong các chain riêng
  `NOVA_ROUTER_PRE` / `NOVA_ROUTER_FWD`; cấu hình dạng
  `forward=tcp:8080:192.168.42.2:80`.

### Thành phần

| Đường dẫn | Vai trò |
|---|---|
| `tools/nat-router-rs/` | Rust crate `nova-router`: `src/lib.rs` (Config, firewall plan, lease parser, 7 unit test) + `src/main.rs` (daemon, CLI, control server TCP 127.0.0.1:8099) |
| `D:/desktop-webapps/VQEAFEngine/examples/router-qeapp-native/` | QEAPP Rust ABI v9 `org.novalinux.natrouter` — UI điều khiển + trạng thái; gọi daemon qua localhost TCP |
| `rootfs-overlay/usr/share/qeaf/preload/router-qeapp.qeapp` | QEAPP được `qeaf-preload` cài như app hệ thống |
| `build/make_rootfs.sh` | Build `nova-router`, thêm gói `iptables-legacy`, preload QEAPP |
| `rootfs-overlay/init` | Chạy `/usr/bin/nova-router daemon` sau khi mount `/opt`/USB mode |

## 3. Cấu hình daemon

File `/opt/state/nat_router.conf` (tự sinh mặc định nếu chưa có):

```ini
# nova-router configuration
enabled=0
auto=0
upstream=wlan0
downstream=usb0
downstream_ip=192.168.42.1
subnet=255.255.255.0
lease_start=192.168.42.2
lease_end=192.168.42.50
max_leases=32
dns=1.1.1.1
# ví dụ port forward:
# forward=tcp:8080:192.168.42.2:80
```

`enabled=1` được lưu khi bấm START/CLI `start`; daemon tự áp dụng lại lúc boot
nếu hai interface đã xuất hiện.

### CLI

```sh
nova-router status      # in trạng thái (hoặc gọi TCP nếu daemon đang chạy)
nova-router start       # Bật NAT, lưu config
nova-router stop        # Tắt NAT, dọn chain, khôi phục ip_forward
nova-router reload      # Đọc lại /opt/state/nat_router.conf và áp dụng
nova-router apply       # Áp dụng trực tiếp config (không cần daemon)
nova-router daemon      # Chạy control server 127.0.0.1:8099 (init gọi)
```

### Giao thức localhost:8099

Một dòng lệnh ASCII: `STATUS`, `START`, `STOP`, `RELOAD`. Trả về các dòng
`key=value` kết thúc bằng `END`:

```text
NOVA-ROUTER 1
enabled=1
applied=1
error=-
upstream=wlan0
upstream_state=up
upstream_ip=192.168.0.19
downstream=usb0
downstream_state=up
downstream_ip=192.168.42.1
gateway=192.168.42.1
dns=1.1.1.1
lease_count=1
lease=02:11:22:33:44:55|192.168.42.2|laptop
forward_count=0
END
```

## 4. QEAPP `NAT Router` (ABI v9)

- Manifest: `id=org.novalinux.natrouter`, `abi_version=9`, quyền
  `ui.display`, `input.receive`, `net.internet`.
- Màn hình 720×1560 hiển thị: trạng thái ONLINE/OFFLINE, ACTIVE/STOPPED,
  upstream Wi-Fi, downstream USB, DNS/gateway, DHCP clients, port forwards;
  nút **START ROUTER / STOP ROUTER** gửi lệnh START/STOP tới daemon.
- Vì `.qeapp` không làm NAT, UI chỉ là **controller**; nếu daemon không chạy
  app hiển thị `CONNECTING...`/`OFFLINE` và không giả vờ đã bật router.
- Build:

```powershell
$QEAF = "D:\desktop-webapps\VQEAFEngine\.venv\Scripts\python.exe"
$SDK  = "D:\desktop-webapps\VQEAFEngine\sdk\cli\qeaf.py"
& $QEAF $SDK build D:\desktop-webapps\VQEAFEngine\examples\router-qeapp-native --config release
& $QEAF $SDK validate D:\desktop-webapps\VQEAFEngine\examples\router-qeapp-native\build\releases\router-qeapp.qeapp
```

## 5. Kiểm thử đã làm

- `cargo test` trong `tools/nat-router-rs`: **7 test pass** (config round-trip,
  validate interface/forward, NAT/forward plan, udhcpd config, lease parser).
- Host daemon control test: `nova-router daemon` + `status/start/stop` qua
  `127.0.0.1:8099` trả đúng `NOVA-ROUTER 1`; START khi thiếu `wlan0/usb0` báo
  lỗi rõ ràng (`upstream wlan0 not found`).
- QEAPP arm64: `qeaf validate` OK; simulator + `qeaf-run-host.exe` chạy
  `create→start→on_tick→stop→destroy`, cấp quyền `net.internet` (0x29),
  không có alloc/timeout.
- **Chưa test NAT thật trên thiết bị** vì không có thiết bị ADB; chưa kiểm
  chứng iptables-legacy + qcacld + USB RNDIS cùng chạy trên máy thật.

## 6. Hạn chế so với esp32_nat_router

- **Không có Wi-Fi SoftAP**: downstream là USB RNDIS, không phải mạng Wi-Fi
  cho điện thoại/laptop không dây. Muốn AP thật cần thêm `hostapd`, xác nhận
  driver/firmware AP mode và concurrent STA+AP (chưa có).
- `udhcpd` do OS init khởi động với `/run/udhcpd.conf` (mặc định cũ có
  `max_leases 1`); daemon ghi config mới nhưng không kill udhcpd đang chạy để
  tránh rớt SSH. Muốn pool nhiều lease cần restart udhcpd có chủ đích.
- Chưa có Web UI/SSH console/WireGuard/MQTT/mDNS/OTA/PCAP như firmware ESP32;
  chỉ port phần cốt lõi: trạng thái, NAT, DHCP/lease, DNS quảng bá, port
  forwarding, bật/tắt.
- Daemon cần quyền root (OS init chạy root). QEAPP UI chỉ nói chuyện với
  daemon qua loopback.
