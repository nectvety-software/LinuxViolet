# Prompt tính năng Wi-Fi (NovaLinux / violet)

Brief tự chứa để giao cho AI/agent làm việc với tính năng Wi-Fi của
NovaLinux trên Redmi Note 7 Pro. Tài liệu chi tiết nằm trong
[wifi.md](wifi.md); file này giữ bối cảnh, ràng buộc và tiêu chí nghiệm thu.

---

Bạn đang làm việc trong repo NovaLinux tại `D:\os-system\LinuxViolet`
(WSL: `/mnt/d/os-system/LinuxViolet`), chạy trên Redmi Note 7 Pro
("violet", SM6150 / Snapdragon 675), kernel 4.14.357-openela-perf,
initramfs Alpine aarch64.

## 1. Mục tiêu

Duy trì và phát triển tính năng Wi-Fi đã có:

- Bring-up firmware/driver: QRTR + modem PIL + WLFW BDF/cal + `icnss` +
  `qcacld`.
- Userland: `wpa_supplicant` (nl80211), `wpa_cli`, `iw`, `udhcpc`.
- UI launcher: quét AP, nối mạng open/WPA2-PSK, nhập mật khẩu, lưu cấu
  hình, hiển thị trạng thái.
- Chẩn đoán và sửa lỗi trên máy thật, không chỉ trên host.

Nhiệm vụ cụ thể sẽ do người dùng đưa (ví dụ: sửa lỗi không quét được, thêm
WPA3, cải thiện UI). Nếu nhiệm vụ mơ hồ, hỏi lại trước khi sửa.

## 2. Ràng buộc an toàn (bắt buộc)

- Chỉ ghi phân vùng `boot`/`recovery` khi có xác nhận rõ ràng của người
  dùng. Không ghi `userdata` trừ khi được yêu cầu riêng.
- Mọi lần flash phải kèm SHA-256, đọc lại để xác minh, và báo bằng chứng
  thật (`VERIFIED`, sha đọc lại, quan sát của người dùng). Không suy đoán
  thành công.
- Không eject ổ Windows `F:` (volume chứa dump OTA).
- Không thay đổi mật khẩu root/SSH, không xoá `/opt/apps`, không định dạng
  phân vùng nếu không có yêu cầu riêng.
- Không bịa log/kết quả. Nếu chưa test được trên máy, ghi rõ "chưa kiểm
  chứng live" và nêu phần đã kiểm chứng (build, preview, unit…).
- Thay đổi firmware/BDF/partition là thay đổi rủi ro cao: giải thích và
  xin xác nhận trước.

## 3. Kiến trúc tóm tắt

```
launcher → wpa_cli/iw → wpa_supplicant (nl80211) → qcacld → icnss
         → WLFW QMI (svc 0x45) → QRTR → qrtr-ns/rmtfs/tqftpserv/pd-mapper
         → modem/WCSS firmware
```

Chuỗi boot do `rootfs-overlay/init` gọi `( sleep 2; /usr/bin/wifi-up.sh ) &`:

1. Symlink phân vùng QRTR (`modemst1` p64, `modemst2` p65, `fsc` p14,
   `fsg` p62), `/dev/uio0 → /dev/qcom_rmtfs_uio1`, `/modem/image` →
   `/lib/firmware/image`, `modem_pr`.
2. Hạ mức restart subsystem (`disable_restart_work`, `restart_level`).
3. Chạy `qrtr-ns`, `rmtfs -P -v`, `tqftpserv -d`, `pd-mapper`.
4. Mở `/dev/subsys_modem` và giữ fd để PIL-boot modem.
5. Chờ log QRTR `server svc=69 inst=1 node=0 port=N` (tối đa 120 s).
6. `wlfwprobe 0 N bdf 15 /modem/image/bdwlan.bin 0x4e4f5641` — tải BDF
   theo segment 6144 byte + `CAL_REPORT`, chờ indication 15 s.
7. `echo ON > /dev/wlan` — load `qcacld`; có thể trả EINVAL sau ~20 s dù
   driver vẫn load.
8. Chờ `wlan0` (tối đa 120 s), `ip link set wlan0 up`.
9. `wpa_supplicant -B -D nl80211 -i wlan0 -c <conf>`, ưu tiên
   `/opt/wifi/wpa_supplicant.conf`, fallback `/etc/wpa_supplicant.conf`.
10. Nếu có mạng lưu sẵn: chờ `wpa_state=COMPLETED` (20 s) rồi
    `udhcpc -i wlan0 -n -q -t 8 -T 2`.

## 4. Hợp đồng giao diện

### 4.1 `wifi-up.sh`

- Chạy nền, mọi output vào `/tmp/wifi-up.log`.
- Không được treo vô hạn; mỗi vòng chờ có giới hạn.
- Không coi `echo ON` rc khác 0 là thất bại.
- Phải giữ tiến trình giữ fd `/dev/subsys_modem`.
- Log các mốc: `wlfw port:`, `wlfwprobe rc=`, `echo ON rc=`, `wlan0 up rc=`,
  `wpa_supplicant rc=`, `udhcpc rc=`.

### 4.2 `wifi-join <ssid> <password|->`

- In đúng một dòng kết quả cuối:
  - `WIFI-OK <ip>`
  - `WIFI-OK no-ip`
  - `WIFI-FAIL <reason>`
- Từ chối SSID rỗng hoặc chứa `"`/`\`.
- **Fast path**: `status` đã `COMPLETED` đúng SSID → trả `WIFI-OK` ngay
  (chỉ DHCP nếu chưa có IPv4), không quét/không bắt tay lại.
- Open: `key_mgmt NONE`. Có mật khẩu: `wpa_passphrase` → hex PSK →
  `key_mgmt WPA-PSK` + `psk <hex>`.
- Tìm network cũ theo SSID trước khi `add_network`; mạng đã lưu không bị
  ghi lại credential khi reconnect.
- Network đã được chọn (`id` trùng `status`) → `reassociate`; ngược lại
  `select_network`. Poll `status` 200 ms × 100 (~20 s).
- Thất bại: xoá network nếu là mới; luôn `save_config`; không để supplicant
  ở trạng thái chọn network sai.
- Thành công: chạy DHCP (chỉ khi chưa có lease), `save_config`, trả IP.

### 4.3 UI (`tools/launcher/launcher.c`)

- `SCR_WIFI`, task `TASK_SCAN`/`TASK_WIFI`.
- `wifi_avail` = tồn tại `wlan0..wlan3`; `wifi_link`/`wifi_ssid`/`wifi_sig`
  lấy từ `iw dev wlan0 link` tối đa 1 lần/giây; IP từ ioctl.
- Quét: `wpa_cli scan`, `sleep 4`, `scan_results > /tmp/wifi-scan`.
- Parse tab: bssid/freq/signal/flags/ssid; bỏ SSID rỗng; gộp trùng SSID
  (giữ mạnh nhất); sắp xếp giảm dần; tối đa 32. Đánh dấu `saved` từ
  `ssid="..."` trong `wpa_supplicant.conf`.
- Mở màn hình Wi-Fi: hiện danh sách cache ngay; chỉ quét khi chưa có.
- AP bảo mật đã lưu: nối ngay, không hỏi mật khẩu.
- Open nếu flags không có `WPA`/`RSN`/`WEP`/`EAP`.
- WEP-only: toast không hỗ trợ.
- Mật khẩu: 8–63 ký tự; sheet `JOIN NETWORK`; `Enter` nối, `Hide`/Back
  huỷ; mask `*`.
- Không chạy lệnh blocking trong UI thread; dùng `start_task`/`poll_task`.

## 5. Vị trí mã nguồn

| Khu vực | File |
|---|---|
| Boot | `rootfs-overlay/init`, `rootfs-overlay/usr/bin/wifi-up.sh` |
| Nối mạng | `rootfs-overlay/usr/bin/wifi-join` |
| Cấu hình | `rootfs-overlay/etc/wpa_supplicant.conf` |
| Build | `build/make_rootfs.sh` |
| WLFW | `out/wlfwprobe.c` (binary `out/wlfwprobe`) |
| Launcher | `tools/launcher/launcher.c`, `tools/launcher/preview.c` |
| Tài liệu | `docs/wifi.md`, `docs/ui.md`, `docs/novalinux.md` |

## 6. Quy trình làm việc

1. **Đọc trước**: `docs/wifi.md` (cơ chế), `docs/ui.md` (UI), đoạn Wi-Fi
   trong `docs/novalinux.md`.
2. **Xác định tầng lỗi** trước khi sửa: firmware/QRTR, driver/netdev,
   supplicant, hay UI. Dùng log §10 của `wifi.md`.
3. **Sửa tối thiểu**, giữ nguyên hợp đồng `wifi-up.sh`/`wifi-join` và
   escape shell hiện có.
4. **Build** bằng WSL theo `build/make_rootfs.sh` và các script boot hiện
   hành; kiểm tra file thiết yếu trong rootfs.
5. **Preview UI** nếu đụng launcher: build `tools/launcher/preview.c`, xem
   `wifi.ppm`/`wifi_password.ppm`.
6. **Kiểm chứng trên máy** theo checklist; chỉ flash khi được phép và kèm
   SHA/read-back.
7. **Báo cáo** theo mẫu §9.

Không được "sửa mò" các tham số modem/partition. Mọi thay đổi liên quan
PIL, BDF, `restart_level`, hoặc phân vùng phải có log chứng minh nguyên
nhân.

## 7. Kiểm chứng bắt buộc

### Mức 1 — Build/host

- Build rootfs không lỗi.
- Có đủ: `wifi-up.sh`, `wifi-join`, `wlfwprobe`, `qrtr-ns`, `rmtfs`,
  `tqftpserv`, `pd-mapper`, `wpa_supplicant`, `wpa_cli`,
  `wpa_passphrase`, `iw`, `wlanmdsp.mbn`, `bdwlan.bin`, `regulatory.db`.
- `wifi-up.sh`/`wifi-join` không còn CRLF; có bit executable.
- Launcher build được; preview Wi-Fi chạy được (nếu sửa UI).

### Mức 2 — Stack trên máy

```sh
cat /tmp/wifi-up.log
cat /tmp/qrtr-ns.log | grep 'server svc=69'   # nguồn port chính thức
qrtr-lookup 69                                # nếu đã copy binary chẩn đoán
ip -br link show wlan0
iw dev wlan0 info
dmesg | grep -i -E 'icnss|qcacld|wlfw'
```

Kỳ vọng:

- Log có `wlfw port: N`, các dòng `seg ... sent`, `CAL_REPORT`,
  `wlan0 up rc=0`.
- `qrtr-lookup` thấy service 69 node 0 port khớp.
- `wlan0` tồn tại, `operstate=up`.

### Mức 3 — Quét/nối/DHCP

```sh
wpa_cli -i wlan0 scan
sleep 4
wpa_cli -i wlan0 scan_results
/usr/bin/wifi-join 'Ten Mang' 'matkhau123'
wpa_cli -i wlan0 status
ip -4 addr show wlan0
cat /opt/wifi/wpa_supplicant.conf
```

Kỳ vọng: có AP trong `scan_results`; `wifi-join` in `WIFI-OK <ip>`;
`wpa_state=COMPLETED`; có `inet`; config có network block.

### Mức 4 — UI và persistence

- Mở Wi-Fi từ Control Center/Settings; thấy thẻ trạng thái và danh sách.
- Chạm AP open → toast kết quả.
- AP bảo mật: mật khẩu <8 hoặc >63 → toast, sheet còn mở; đúng → nối.
- `No IP address` hiển thị khi associate nhưng chưa có lease.
- Status bar/dashboard/Control Center cập nhật đúng.
- Reboot (khi được phép): mạng tự nối, có IP.

### Mức 5 — Không hồi quy

- SSH/USB RNDIS vẫn hoạt động; không mất shell sau khi Wi-Fi lên.
- Không có reboot do lỗi modem khi đang test.
- Các màn hình khác của launcher không bị ảnh hưởng.

Nếu không thể chạy Mức 2–5 (máy không kết nối), báo rõ chỉ đạt Mức 1 và
không tuyên bố tính năng đã hoạt động.

## 8. Bẫy thường gặp

- **Port WLFW động**: không hardcode; luôn đọc từ `qrtr-ns.log` hoặc
  `qrtr-lookup`.
- **Client ID**: luôn truyền `0x4e4f5641` khi chạy `wlfwprobe` trong boot;
  ID mặc định trong mã là của `icnss` và có thể đè đăng ký.
- **`echo ON` rc=22 sau ~20 s**: bình thường; chỉ kiểm tra `wlan0`.
- **Psoc idle ~11 s**: up interface ngay khi netdev xuất hiện.
- **Supplicant config**: nếu `/opt` mount, phải dùng
  `/opt/wifi/wpa_supplicant.conf`; nếu không, credential mất sau reboot.
- **Quote SSID**: từ chối `"`/`\`; dùng `shq()` khi ghép lệnh shell.
- **Plaintext PSK**: chỉ hex được đặt vào supplicant; không log mật khẩu.
- **UI thread**: không gọi lệnh có `sleep`/chờ mạng trực tiếp trong handler;
  dùng `start_task`/`poll_task`.
- **Scan results**: cột tab, SSID có thể rỗng (hidden) — bỏ qua; gộp trùng
  theo SSID và giữ tín hiệu mạnh nhất.
- **No IP ≠ no link**: đừng báo "Not connected" khi đã associate nhưng
  DHCP chưa xong.
- **WEP-only**: không mở sheet mật khẩu WPA; báo không hỗ trợ.
- **Route mặc định**: nối Wi-Fi có thể đổi route; kiểm tra SSH qua USB nếu
  mất kết nối.
- **SSR**: không bật lại restart tự động khi chưa hiểu hậu quả; có thể làm
  máy reboot khi firmware lỗi.
- **Firmware/BDF**: không chỉnh sửa/thay thế file stock nếu chưa có bằng
  chứng và xác nhận; sai BDF có thể làm WLAN không lên.

## 9. Định nghĩa hoàn thành và mẫu báo cáo

Một thay đổi chỉ được coi là hoàn thành khi:

- Build sạch; các file thiết yếu tồn tại.
- Hợp đồng `wifi-join` (output, mã lỗi) và `wifi-up.sh` (log, thứ tự)
  không bị phá vỡ.
- Các kiểm chứng ở mức cao nhất có thể đã chạy, với lệnh và output thật.
- Không có thay đổi ngoài phạm vi; không đụng phân vùng nếu không được phép.

Báo cáo:

```
## Tóm tắt
<1-3 câu: thay đổi gì, vì sao>

## Tầng lỗi / nguyên nhân
<log, dmesg, hành vi quan sát>

## Thay đổi
- file: mô tả ngắn

## Kiểm chứng
- Lệnh: ...
  Kết quả: ...
- Mức đã đạt: 1/2/3/4/5
- Chưa kiểm chứng: ... (nếu có)

## Rủi ro / việc tiếp theo
- ...
```

Không dùng từ "đã sửa xong" nếu chưa có bằng chứng; không hứa hẹn kết quả
chưa đo.

