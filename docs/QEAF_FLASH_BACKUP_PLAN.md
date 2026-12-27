# QEAF Os — sao lưu, khôi phục và kiểm chứng trên thiết bị (`violet`)

## 1. Bản sao lưu trước khi nạp (đã hoàn tất, đã xác minh)

Thư mục: `out/backups/2026-12-25-pre-qeaf-baremetal/` (ngoài thiết bị, trên PC).
Tạo bởi `tools/qeaf_backup.py` (chỉ đọc `/opt/filecat` qua SSH, không sửa phân vùng).

| Ảnh | Phân vùng | Kích thước | SHA-256 |
|---|---|---|---|
| `boot.img` | `/dev/mmcblk0p76` | 67.108.864 B (64 MiB) | `de8deee566350aa9e936588f4610d187965311a89268fcd5b31c4735ffda31d6` |
| `recovery.img` | `/dev/mmcblk0p77` | 67.108.864 B (64 MiB) | `7947925db5414737a21449fbefcd80b3b36a48f74cdb6f89fa89e026a9c27ba9` |
| `misc.img` | `/dev/mmcblk0p50` | 4.194.304 B (4 MiB) | `9c2c7c8e810d97d5fa4206b867cfc8c30118eb3f01c63ca76a2a593267a74aae` |

`sha256sum -c manifest.sha256` → **OK** cho cả 3 ảnh. Cả `boot.img` và `recovery.img`
đều có header `ANDROID!`, kernel 19.251.596 B → đây là hai bản Linux/QEAF Os đã
từng chạy trên máy, dùng để rollback.

**`recovery` (p77) chưa bị ghi trong phiên này** → luôn là đường khôi phục phần cứng.

## 2. Đường khôi phục

### 2.1 Từ recovery trên máy (khuyến nghị)

1. Tắt nguồn, giữ **Volume Up + Power** tới khi recovery hiện (đường đã kiểm chứng
   trên `violet`; BCB `misc` **không** vào recovery được trên bootloader này).
2. Recovery tạo USB RNDIS: PC `192.168.42.x`, máy `192.168.42.1`, SSH
   `root` / `novalinux`.
3. Trên PC:
   ```sh
   cd /mnt/d/os-system/QEAF
   bash out/backups/2026-12-25-pre-qeaf-baremetal/restore.sh
   ```
   Script kiểm `manifest.sha256`, upload `boot.img`/`recovery.img` và chạy
   `/usr/bin/nova-flash <img> boot|recovery --yes` (ghi + đọc lại từng byte).

### 2.2 Từ stock ABL fastboot (nếu recovery cũng không lên)

Giữ **Volume Down + Power**, dùng `fastboot flash boot <boot.img>` và
`fastboot flash recovery <recovery.img>` với ảnh trong thư mục backup.
**Không** ghi `xbl`, `abl`, `modem`, `persist`, `vbmeta`.

## 3. Nhật ký kiểm chứng thiết bị (2026-12-25 19:42–19:48 UTC+7)

1. `tools/qeaf_backup.py --out out/backups/2026-12-25-pre-qeaf-baremetal` → `BACKUP_OK`, `sha256sum -c` OK.
2. Upload `out/boot-qeaf.img` (`fec6db2e…`, 28.708.864 B) → `/usr/bin/nova-flash /tmp/qeaf-boot.img boot --yes` →
   `VERIFIED: boot (/dev/mmcblk0p76) written and read back byte for byte`.
3. `echo b > /proc/sysrq-trigger` → máy reboot vào ABL → QEAF kernel.
4. Quan sát trên PC sau reboot:
   - SSH `192.168.42.1:22` **không còn** (dự kiến: kernel QEAF chưa có TCP/IP/RNDIS).
   - USB liệt kê `Unknown USB Device (Device Descriptor Request Failed)` (`VID_0000&PID_0002`)
     → DWC3 gadget đã kích hoạt nhưng **enumeration chưa thành công**.
   - Điều này chứng tỏ ABL đã chấp nhận ảnh và nhảy vào kernel QEAF, **nhưng**
     chưa thể tuyên bố Fastboot USB hoạt động.
5. Nguyên nhân đã xác định và sửa trong mã (chưa kịp nạp lại lên máy):
   - `bMaxPacketSize0` ghi `512` (chỉ đúng cho SuperSpeed) → sửa thành `64` cho USB 2.0 High-Speed.
   - Thiếu invalidate D-cache cho event ring trước khi đọc TRB sự kiện.
   - `DEPCMD_STARTTRANSFER` thiếu `DWC3_DEPCMD_PARAM_SHIFT = 16`.
   - `SET_ADDRESS` áp dụng quá sớm → dời sang sau status IN stage.
   - EP0 DEPCFG maxpacket đổi `512 → 64`.
6. Ảnh đã sửa (build + 20 unit test OK, **chưa flash**):
   `out/boot-qeaf.img` — sha256 `d3b163b1c4c2bb95bb78d2ec7323ecd53cb410e9379b902828f535aa711aec29`
   (kernel `6f7a3c3d…`, `Image.gz` `3325a724…`, initramfs `out/qeaf-initramfs.cpio.lzma`).

## 4. Cần thao tác vật lý để tiếp tục

Vì QEAF kernel hiện không có USB fastboot hoạt động lẫn SSH, **không thể reboot từ xa**.
Cần giữ **Volume Up + Power** (hoặc **Volume Down + Power** vào stock fastboot)
để về recovery/ABL, sau đó flash ảnh đã sửa hoặc chạy `restore.sh` để khôi phục
hoàn toàn về trạng thái trước đó. Chưa có thao tác nào khác được thực hiện trên máy.
