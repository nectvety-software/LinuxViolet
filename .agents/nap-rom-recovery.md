# Nạp ROM và Recovery — NovaLinux violet

Quy trình thực tế để ghi `boot` (ROM NovaLinux) và `recovery` trên Redmi Note
7 Pro ("violet", SM6150). Tài liệu chỉ dùng các công cụ có sẵn trong repo:
`tools/serve.py`, `rootfs-overlay-recovery/usr/bin/flash-image` (và các wrapper
`flash-novalinux`, `restore-lineage`, `list-parts`).

## 1. Nguyên tắc an toàn (bắt buộc)

- Chỉ ghi phân vùng `boot` (p76) hoặc `recovery` (p77) khi có xác nhận rõ
  ràng của người dùng. Mỗi lần chỉ ghi đúng phân vùng được yêu cầu.
- **Không ghi `userdata`** (p87, ext4, chứa store `/opt/apps`) trừ khi được
  yêu cầu riêng. `flash-image` không bao giờ tự chọn phân vùng.
- Trước mỗi lần flash: sao lưu p76 (và p50) vào `D:\backups\violet-before-flash-…`
  rồi mới ghi. Nếu vào recovery bằng BCB (`boot-recovery` ghi vào `/dev/mmcblk0p50`),
  **phải zero 2 KB đầu của p50** (`dd if=/dev/zero of=/dev/mmcblk0p50 bs=2048 count=1
  conv=fsync && sync`, đọc lại sha256 = sha của 2048 byte 0) trước khi reboot, nếu
  không bootloader sẽ vào lại recovery. Vào recovery bằng phím (Vol+ + Power) thì
  p50 vẫn zero sẵn — luôn kiểm tra.
- Sau flash, `/usr/bin` (initramfs) là bản trong ảnh; mọi bản hot-swap/hot-fix trong
  `/opt/state/*.bin` không còn được dùng — xoá hoặc bỏ qua. Dữ liệu `/opt` (userdata)
  giữ nguyên.
- **Giới hạn kích thước boot của violet:** boot 48,96 MB chạy được; boot 55,45 MB
  rơi vào fastboot (bootloader từ chối). Giữ boot image dưới ~49 MB (ramdisk
  ≲ 29,1 MB); khi thêm binary lớn (ví dụ `nova-browser` 7,3 MB) phải kiểm tra lại
  kích thước (`out/boot-novalinux.img` 49.000.448 B của 2027-01-01 là an toàn).
- Không eject ổ `F:` trên Windows (volume chứa dump OTA).
- Bằng chứng thành công phải là kết quả đo thật: dòng `VERIFIED`, SHA-256 đọc
  lại khớp, mắt người dùng thấy máy chạy — không phải giả định.
- Khi ảnh mới dài hơn phân vùng, `flash-image` từ chối ghi (kiểm tra
  `sizeKiB` bằng `list-parts` trước). Boot/recovery violet đều 64 MiB.

## 2. Ảnh và phân vùng liên quan

| Tệp trong `out/` | Ghi vào | Kích thước thực tế |
|---|---|---|
| `boot-novalinux.img` | `boot` = `/dev/mmcblk0p76` (64 MiB) | ~48,9–49,1 MB (giữ dưới ~49 MB) |
| `recovery-novalinux.img` | `recovery` = `/dev/mmcblk0p77` (64 MiB) | ~24,6 MB (24.588.288 B, không đổi từ v0.5.1) |
| `boot-lineage.img` | `boot` (khôi phục LineageOS) | 64 MiB |
| `recovery-lineage.img` | `recovery` (khôi phục recovery gốc) | 64 MiB |
| `boot-backup-p76.img` | bản sao lưu boot trước khi cài NovaLinux | 64 MiB |

Ảnh đang chạy trên máy (17:00 UTC+7 01/01/2027, `flash-image boot` `VERIFIED`):
**Alpine legacy boot `4e06d4cb4983215c…`** — `out/boot-novalinux-gles.img`
(49.000.448 B, initramfs `04c169c3…` 29.102.035 B, `make_rootfs.sh` +
`build_boot.sh` từ `main`): vân tay `nova-fingerprint`/`nova-fptouch`, kho bảo
mật `nova-vault`, Files/Gallery/Shell mới, backend GLES + probe `egl_info`/
`gles_frame_test`/`vqg_gles_test` trong `/usr/bin`. Backup trước flash:
`D:\backups\violet-before-flash-gles-20270101\boot-p76-ae271ea9.img` (boot cũ
`6654902e…`, 48.963.584 B, initramfs `f5e20138…`) + `misc-p50-before.img`.
Ảnh này **không có `nova-browser`** (7,3 MB, bỏ để giữ boot ~49 MB).

Số phân vùng luôn tra theo **tên** bằng `gptnames`/`list-parts`, không
hard-code p76/p77. Trên máy hiện tại:

```
boot            76      65536 KiB    64 MiB    /dev/mmcblk0p76
recovery        77      65536 KiB    64 MiB    /dev/mmcblk0p77
userdata        87      114016219 KiB 111343 MiB /dev/mmcblk0p87
```

## 3. Chuẩn bị trên PC

1. Copy ảnh mới từ WSL sang `D:/os-system/LinuxViolet/out/` và lấy hash:

   ```sh
   sha256sum out/boot-novalinux.img out/recovery-novalinux.img
   ```

2. Bật HTTP server phục vụ `out/` trên cổng 8000:

   ```sh
   D:/Program/Python/python.exe D:/os-system/LinuxViolet/tools/serve.py
   ```

   Kiểm tra nhanh: `curl -I http://127.0.0.1:8000/boot-novalinux.img` → 200.
   Chi tiết: [docs/http-server.md](../docs/http-server.md).

3. Fastboot (platform-tools có trong `PATH`):

   ```sh
   fastboot devices
   ```

   Bootloader phải đã mở khoá (`androidboot.verifiedbootstate=orange`). Nếu
   `fastboot devices` trống: cài driver Google USB / kiểm tra cáp, chế độ
   fastboot (tắt máy, giữ **Volume Down + Power**).

## 4. Quy trình A — Cài/cập nhật recovery (p77)

Mục đích: đưa `recovery-novalinux.img` lên p77 để mọi lần sau chỉ cần vào
recovery là có UI cảm ứng + SSH + `flash-image`.

### A1. Boot tạm recovery từ fastboot (không ghi gì)

```sh
fastboot boot out/recovery-novalinux.img
```

`fastboot boot` chỉ nạp ảnh vào RAM — điện thoại chạy recovery ngay, phân
vùng chưa bị thay đổi. Chờ máy lên `violet-recovery` (UI cảm ứng, hoặc
console COM qua `ttyGS0`, 115200).

### A2. Kiểm tra kết nối

```sh
ssh root@192.168.42.1        # mật khẩu: novalinux
```

Hoặc dùng console COM. Trong recovery: `list-parts` phải in được bảng GPT.

### A3. Ghi recovery vào p77 (có xác minh)

```sh
flash-image recovery http://192.168.42.2:8000/recovery-novalinux.img <sha256> -y
```

- `<sha256>` là hash của `out/recovery-novalinux.img` (bước 3.1).
- Không truyền `-y` để được hỏi `[yes/no]`; chỉ dùng `-y` khi đã được phép.
- Lệnh tải ảnh về `/tmp/img`, kiểm SHA, `dd` vào p77, đọc lại và so sánh.

Kết quả đúng duy nhất:

```
flash-image: recovery = /dev/mmcblk0p77 (64 MiB)
/tmp/img: OK
VERIFIED: recovery (/dev/mmcblk0p77) written and read back byte for byte
sha256 <hash khớp hash nguồn>
```

### A4. Khởi động lại vào recovery mới

```sh
reboot -f
```

Sau đó vào lại recovery (tắt máy rồi giữ **Volume Up + Power**, hoặc
`fastboot boot out/recovery-novalinux.img` nếu chưa chắc). Xác nhận
`hostname` = `violet-recovery` và SSH/UI hoạt động trước khi nạp ROM.

> Ghi p77 từ chính recovery đang chạy là an toàn vì initramfs nằm trong RAM,
> nhưng vẫn phải thấy `VERIFIED`. Nếu cập nhật p77 qua fastboot thay thế:
> `fastboot flash recovery out/recovery-novalinux.img` — cách này không có
> bước đọc lại của `flash-image`, nên ưu tiên A3 khi cần bằng chứng byte-level.

## 5. Quy trình B — Nạp ROM NovaLinux (p76)

Điều kiện: recovery NovaLinux đã có trên p77 (Quy trình A) hoặc đang boot tạm
bằng `fastboot boot`; HTTP server đang chạy; ảnh + SHA mới đã nằm trong `out/`.

1. **Vào recovery** (UI cảm ứng hoặc `ssh root@192.168.42.1`).
2. **Kiểm tra tải ảnh** (tuỳ chọn, trước khi ghi):

   ```sh
   wget -q -O /tmp/img http://192.168.42.2:8000/boot-novalinux.img
   sha256sum /tmp/img
   ```

   Hash phải khớp `out/boot-novalinux.img` trên PC.
3. **Ghi boot**:

   ```sh
   flash-novalinux <sha256> -y
   # tương đương:
   flash-image boot http://192.168.42.2:8000/boot-novalinux.img <sha256> -y
   ```

   `flash-novalinux` lấy URL từ script (mặc định
   `http://192.168.42.2:8000/boot-novalinux.img`); nếu bỏ `<sha256>` thì
   `flash-image` chỉ kiểm tra được giới hạn kích thước, **không** xác minh
   nội dung — luôn truyền hash.
4. **Đọc bằng chứng**: dòng `VERIFIED: boot (/dev/mmcblk0p76) written and
   read back byte for byte` + `sha256` khớp hash nguồn.
5. **Khởi động lại**:

   ```sh
   reboot -f
   ```

   `reboot` thường (busybox) có thể không reboot; dùng `reboot -f`.
6. **Kiểm tra sau nạp** (chờ 60–90 s, RNDIS/SSH xuất hiện lại):

   ```sh
   ssh root@192.168.42.1 "hostname; uname -a; cat /proc/uptime"
   # kỳ vọng: violet-linux, 4.14.357-openela-perf..., uptime nhỏ

   ssh root@192.168.42.1 "sha256sum /usr/bin/nova-launcher"
   # khớp hash binary đã build trong /root/build/rootfs/usr/bin/nova-launcher

   ssh root@192.168.42.1 "mount | grep /opt; ls /opt/apps"
   # userdata (p87) vẫn mount, app cũ còn nguyên
   ```

   Mắt người dùng xác nhận launcher hiển thị đúng trên máy.

## 6. Khôi phục LineageOS

- **Khôi phục boot**: trong recovery NovaLinux chạy

  ```sh
  restore-lineage -y
  # hoặc: flash-image boot http://192.168.42.2:8000/boot-lineage.img <sha256> -y
  ```

  rồi `reboot -f`. Ảnh `boot-lineage.img` là bản boot gốc trích từ OTA.

- **Khôi phục recovery gốc**: ghi `recovery-lineage.img` bằng `flash-image
  recovery ...` (đang ở recovery NovaLinux), hoặc từ fastboot:
  `fastboot flash recovery out/recovery-lineage.img`.

- Bản sao lưu boot trước khi cài NovaLinux nằm ở `out/boot-backup-p76.img`.

## 7. Bảng lệnh trong recovery

| Lệnh | Chức năng |
|---|---|
| `list-parts` | In bảng GPT: tên, partno, sizeKiB, sizeMiB, device |
| `gptnames` | In `name partno sizeKiB` (dùng nội bộ bởi các script) |
| `flash-image <part> <url\|file> [sha256] [-y]` | Tải/đọc ảnh, kiểm SHA, ghi phân vùng, đọc lại so sánh |
| `flash-novalinux [sha256] [-y]` | `flash-image boot` với ảnh NovaLinux từ server |
| `restore-lineage [-y]` | `flash-image boot` với `boot-lineage.img` |
| `reboot -f` | Khởi động lại ngay |

Cấu hình URL/hash của UI recovery nằm ở `/etc/recovery.conf`
(`NOVA_BOOT_URL/SHA`, `LIN_BOOT_URL/SHA`, `NOVA_REC_URL`, `LIN_REC_URL/SHA`).
Hash boot NovaLinux được **nhúng lúc build recovery**, nên sau khi đổi boot
image phải build lại recovery nếu muốn `flash-novalinux` không kèm hash vẫn
kiểm đúng hash mới.

## 8. Checklist xác minh (dán vào báo cáo)

- [ ] `fastboot devices` thấy thiết bị; bootloader đã mở khoá.
- [ ] HTTP server 8000 chạy; `curl -I` ảnh trả 200.
- [ ] Vào được recovery: `hostname` = `violet-recovery`.
- [ ] `list-parts` thấy đúng `boot`/`recovery`/`userdata`.
- [ ] Lệnh flash in `VERIFIED ... written and read back byte for byte`.
- [ ] SHA-256 trong output khớp file trong `out/`.
- [ ] Sau `reboot -f`: `hostname` = `violet-linux`, SSH vào được.
- [ ] `sha256sum /usr/bin/nova-launcher` khớp binary đã build.
- [ ] `/opt` (userdata) vẫn mount, dữ liệu app còn.
- [ ] Người dùng xác nhận bằng mắt trên màn hình điện thoại.

## 9. Lỗi thường gặp

| Triệu chứng | Nguyên nhân / xử lý |
|---|---|
| `partition 'boot' not found` | `gptnames` không đọc được GPT hoặc sai tên; chạy `list-parts` |
| `image is N bytes, partition holds M` | Ảnh lớn hơn phân vùng (boot/recovery 64 MiB) — build lại hoặc kiểm tra đúng ảnh |
| `download failed` | Server chưa chạy, firewall, hoặc sai IP PC (`ipconfig` adapter RNDIS phải `192.168.42.2`) |
| `sha256 mismatch` | Ảnh trong `out/` khác hash truyền vào — copy lại ảnh mới, lấy hash mới |
| `dd failed` / `readback failed` | Lỗi ghi/đọc eMMC — **không reboot**, chạy lại và đọc kỹ thông báo |
| `VERIFY FAILED: A != B` | Ghi hỏng hoặc ảnh đổi giữa chừng; flash lại từ đầu, không bỏ qua |
| SSH không vào được sau reboot | Chờ thêm 60–90 s (udhcpd/dropbear khởi động lại mỗi 20 s); kiểm tra adapter RNDIS; xem console COM |
| `text file busy` khi thay binary | `pkill -x nova-launcher` (hoặc `recovery-ui`) rồi `rm` trước khi ghi đè |
| `reboot` không có tác dụng | Dùng `reboot -f`; nếu vẫn không reboot (đã gặp trên Alpine 2027-01-01): `sync; echo b > /proc/sysrq-trigger` (không bao giờ ghi chuỗi khác vào sysrq-trigger — mỗi ký tự là một lệnh sysrq) |
| Máy rơi vào fastboot sau khi flash | Boot image quá lớn so với giới hạn bootloader (>~49 MB, ví dụ 55,45 MB) hoặc lỗi ảnh; khôi phục từ `fastboot flash boot <backup p76>`/recovery |
| Shell mới kẹt D trong `open("/dev/dri/card0")` sau khi restart shell | Không kill shell khi app khác (Firefox/Xorg) đang giữ DRM/foreground; `kill` shell lúc đó sẽ để tiến trình respawn kẹt trong `_sde_kms_post_open` (UI đứng, SIGKILL chờ mãi) → khởi động lại máy (`sync; echo b > /proc/sysrq-trigger`) |
| Máy treo sau khi chạy probe GLES/Zink | Đã gặp 2027-01-01 (mất ping/SSH/COM5 sau `vqg_gles_test`/`gles_frame_test`); kiểm tra `dmesg | grep -i -E "kgsl|fault|Power-off reason"` khi máy lên lại; nếu tái diễn thì không bật `VQG_BACKEND=gles` trên máy thật |
| Recovery lên nhưng không có UI | `recovery-ui` ưu tiên `/dev/fb0`, fallback DRM/KMS; xem `/tmp/ui.out` qua SSH/console |

## 10. Ghi chú vận hành

- Ảnh boot NovaLinux hiện tại: xem `sha256sum out/boot-novalinux.img`; không
  hard-code hash trong tài liệu vì mỗi lần build lại thay đổi.
- **Ảnh FM chưa flash:** `out/boot-novalinux-fm.img` (49.045.504 B, sha256
  `377b29bc…`, chứa `qca-fm` `/dev/radio0` + `qca-fwload` + `fmctl`) đã build
  ngày 2027-01-02 nhưng **chưa flash** (chờ người dùng xác nhận); máy vẫn chạy
  boot `4e06d4cb…`. Ảnh được repack khi tạm ẩn `nova-browser` (8,4 MB) để giữ
  boot ≤ ~49 MB — nếu build lại mà vượt giới hạn thì ẩn tương tự. Xem
  `docs/fm-radio.md` §6, `kernel/fm/README.md`.
- **Nhánh `main` build ảnh Alpine legacy** (`make_rootfs.sh` → `build_boot.sh` →
  `build_boot` output `boot-novalinux.img`); điện thoại đang chạy ảnh legacy này.
  `build_native_initramfs.sh` trên main **không có** khối GPU/audiod (chỉ ở nhánh
  backup `08f005c`) và dừng ở khối AI vì thiếu `tools/nova-ai/llama-server.sh`
  → không dùng nhánh native để flash máy từ main.
- Quy trình flash tự động đã dùng (2027-01-01): `tmp/zcode_flash_security.py`
  (đổi `IMG`/`EXPECT` theo ảnh mới): ghi BCB → reboot → chờ `violet-recovery` →
  backup p76/p50 → upload `/tmp/new-boot.img` → `flash-image boot … -y`
  (`VERIFIED`) → zero p50 → `reboot -f` → chờ `violet-linux` → so hash các
  binary chính (`sha256sum /usr/bin/nova-…`) + `nova-fingerprint status` +
  `nova-vault status`. Log chứng cứ: `CHANGELOG/2027-01-01.md` mục 13:45/15:40.
- Toàn bộ chuỗi build (WSL): `build/build_kernel.sh` →
  `build/make_rootfs.sh` → `build/build_boot.sh`; recovery:
  `build/make_recovery.sh`. Ảnh ra `/root/build/out/`, copy sang `out/`.
- Không dùng pipeline `| tail`/`| head` khi chạy script build (exit code bị
  che); kiểm tra mã trả về của chính script.
- Không flash tự động trong script/agent: mọi lệnh ghi p76/p77 phải chờ
  người dùng xác nhận.
