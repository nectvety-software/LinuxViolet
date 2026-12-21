# FIRMWARE INVENTORY — NovaLinux (violet)

Nguyên tắc: chỉ liệt kê file lấy từ dump stock hoặc phân vùng firmware có thật
trên máy. Không tạo file giả, không bịa hash. Giấy phép các blob Qualcomm
**chưa được xác định** trong repo; không tái phân phối ngoài phạm vi thiết bị
cá nhân khi chưa kiểm tra quyền.

Nguồn firmware của ảnh legacy là dump firmware stock; Nova Native không lấy
blob từ `/root/build/rootfs`. Ảnh native chỉ đóng gói firmware nằm trong
`rootfs-overlay/lib/firmware`; lúc boot, `nova-init` mount phân vùng chính
thức `modem` (p82, vfat) và `bluetooth` (p38, vfat) chỉ đọc tại `/modem` và
`/btfw`, rồi tạo alias cho kernel driver.

## 1. WLAN / WCSS

| File | Kích thước | SHA-256 | Nguồn | Cài đặt | Phụ thuộc | Trạng thái |
|---|---|---|---|---|---|---|
| `wlanmdsp.mbn` | 3.694.580 | `cda09c2a5c0352225505a7b23161c1628b42e98cd4ad4132770a5dc9fe4b700a` | stock-firmware `vendor/firmware_mnt/image` | `/lib/firmware/` | `icnss`, WLFW, qcacld | VERIFIED (Wi-Fi chạy) |
| `bdwlan.bin` | 26.328 | `38ecb9a2d5ad40c210d5cd1edadb18a0b374fe6cb194c3c8130c3cfe212e9df7` | stock-firmware | `/lib/firmware/` (kèm `bdwlan.b0b…b38`) | WLFW BDF handshake | VERIFIED (BDF tải qua WLFW) |
| `WCNSS_qcom_cfg.ini` | — | `de1961faac00fc6c004aea21c82f731bd2905c8db3e6026a8d1638d080acb3c9` | stock-firmware `etc/wifi` | `/etc/wifi`, `/vendor/etc/wifi`, `/lib/firmware/wlan/qca_cld` | qcacld | VERIFIED |
| `regulatory.db`, `regulatory.db.p7s` | — | chưa băm | gói wlan-pkgs | `/lib/firmware/` | wireless-regdb | VERIFIED |

## 2. ADSP (LPASS)

`make_rootfs.sh` copy `adsp.*` từ dump stock vào `/lib/firmware/`. Trên máy
audit, init còn symlink `modem.*` từ `/modem` và ADSP có thể được PIL boot từ
đó. **Hai nguồn có hash `adsp.mdt` khác nhau** — cần chọn một nguồn chuẩn.

| File | SHA-256 | Ghi chú |
|---|---|---|
| `adsp.mdt` (stock-firmware) | `4d6a530b2fa38564f48960ab7b8b77a26be87b75257f1e25fa26bc0ef1a03e78` | Nguồn build initramfs |
| `adsp.mdt` (`/modem/image` trên máy) | `cb9ddd2b95c72ca775da4cb69215e7908ad82e2f57f0fdbe210048707f5030ef` | Nguồn trên phân vùng modem |
| `adsp.b00` (stock-firmware) | `da9b91ec6f072108e86836bebcf58f1196d357dc7b7b380d21514f4a8345deb0` | Segment đầu |
| `adsp.b01` (stock-firmware) | `25326dd52f95b8dbfd941fbb67cd1ffb5dfcf584f83346c7eaa8e8a42c6d2393` | Segment |

Có 29 segment `adsp.b*` trên máy (b00..b27 + khác). Trạng thái: BLOCKED —
ADSP PDR "service in use" nhưng không tạo soundcard.

## 3. Modem

| File | SHA-256 | Ghi chú |
|---|---|---|
| `/modem/image/modem.mdt` | `b05da05ee56d3b849299e4e569db08b7350fb5e5793ddff393f75f5421edab53` | Manifest modem trên máy |
| `modem.b*` | chưa băm | Nhiều segment; cần băm khi đóng gói firmware manager |

Trạng thái: PARTIAL — modem PIL-boot phục vụ Wi-Fi/QRTR; chưa có voice/SMS.

## 4. Bluetooth (WCN3990)

Nguồn: phân vùng `bluetooth` p38 (`/btfw/image`). Driver `hci_qca` tìm
`/lib/firmware/qca/`. `init` symlink `crbtfw*.tlv` và `crnv*.bin`.

| File | Kích thước | SHA-256 | Trạng thái |
|---|---|---|---|
| `crbtfw21.tlv` | 225.404 | `4a1998eef76da58e7e981469e1690fca72de1494cc1e07cf528760eb5c3d30af` | Dùng cho WCN3990; BLOCKED |
| `crnv21.bin` | 4.619 | `d54c691b03b6ffb0e4940300c65504ecf09acdb42af269c388e3875d03c9cab5` | NVM; BLOCKED |
| `crbtfw20.tlv` | 56.180 | `d9afa5d9facd528f437e83bcc8147681afd432296ebbba5e77904c13fab28209` | Fallback |
| `crnv20.bin` | 3.936 | `6c96fe067860a79813b466a1d4644dc2748a4191b21a986a44d2cc0fe6ccaca7` | Fallback |
| `crbtfw11.tlv` | 29.368 | `d6532b99875890fb7969874ff6e904939ca0d6f2d2bd1e1fd3ae86470bebc9f5` | Fallback |
| `crnv11.bin` | 2.798 | `206deb651dcfd187d1fd39f1f064af20324d1b4e28dcd72f5ed23bb8ef605d00` | Fallback |

Các bộ `apbtfw*`, `cmbtfw*` khác cũng có trên phân vùng; chưa dùng.

Ghi chú quan trọng: `crbtfw21.tlv` (225.404 B) có cùng hash với
`apbtfw11.tlv` (225.404 B) trong dump — cần xác minh đây là file đúng cho
WCN3990 trước khi kết luận.

## Cập nhật 2026-12-16

- **TAS2563**: `tas2563_uCDSP.bin` trong repo, 28.871 B, SHA-256
  `84e067e42f59ecc98a6c371de9dfa1daea541a135d88dabd0175a15afebb8550`
  (`rootfs-overlay/lib/firmware/`). Driver `SND_SOC_TAS2563` nạp khi probe.
- **WCN3990 Bluetooth**: trên máy `/lib/firmware/qca/` có `crbtfw21.tlv`,
  `crnv21.bin` (hash ở §4). Chưa có bằng chứng driver nạp thành công; file
  `crbtfw21.tlv` trùng hash với `apbtfw11.tlv` trong dump nên phải xác minh
  đây đúng là firmware BT trước khi kết luận.
- **WLAN**: `wlanmdsp.mbn`, `bdwlan.*`, `WCNSS_qcom_cfg.ini` có trên máy và
  Wi-Fi nối được; nguồn là dump stock của chính thiết bị.
- **ADSP/Modem**: hai nguồn `adsp.mdt` khác hash (stock-firmware vs phân vùng
  `/modem`). Cần chọn một nguồn chuẩn rồi ghi hash vào build manifest.
- **Giấy phép**: toàn bộ blob Qualcomm là tài sản độc quyền, không có giấy
  phép tái phân phối rõ ràng trong repo. Chỉ dùng cho thiết bị cá nhân sở hữu;
  không đưa blob vào bản phát hành công khai khi chưa kiểm tra quyền.
  Nguồn và license từng nhóm: `FIRMWARE_SOURCE_INDEX.md`.

## 5. Quy trình thêm firmware mới

1. Xác định nguồn (dump OTA, phân vùng máy) và ghi đường dẫn.
2. Băm SHA-256 và ghi kích thước.
3. Ghi driver phụ thuộc + đường dẫn cài đặt.
4. Kiểm tra license/quyền phân phối trước khi đưa vào repo.
5. Thêm bước kiểm tra tồn tại/hash vào `make_rootfs.sh`; không im lặng bỏ qua.
6. Chỉ đánh VERIFIED sau khi có log driver tải thành công và chức năng chạy.

## Nova Native packaging policy

- `build/build_native_initramfs.sh` copies only `rootfs-overlay/lib/firmware`
  and records each bundled file's source, size, and SHA-256 in the image
  manifest. It does not copy ADSP/WLAN files from the legacy rootfs.
- Modem and Bluetooth files are supplied at runtime by the device's official
  read-only partitions and linked by `nova-init`; partition firmware is not
  embedded in the initramfs.
- The legacy rootfs has ADSP/WLAN files that differ from files under
  `/modem/image`. Until an allowed source for matching ADSP/WLAN files is
  available under `rootfs-overlay/lib/firmware`, Nova Native must treat
  sound-card registration and WLFW bring-up as requiring device verification.
  Do not infer success from host build results.
