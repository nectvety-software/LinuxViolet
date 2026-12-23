# FLASH_WORKFLOW - build rootfs/boot image và nạp qua recovery

Quy trình chuẩn để build và triển khai NovaLinux lên Redmi Note 7 Pro
(`violet`), cùng cách tự động hoá bằng MCP. Mọi thao tác ghi phân vùng đều có
bước xác minh đọc lại.

## 1. Build

### 1.1 Nhánh legacy Alpine (rollback / dự phòng)

Chạy trong WSL:

```sh
cd /mnt/d/os-system/LinuxViolet
bash build/make_rootfs.sh          # -> /root/build/initramfs.cpio.lzma
bash build/build_boot.sh          # -> /root/build/out/boot-novalinux.img
cp /root/build/out/boot-novalinux.img out/
sha256sum out/boot-novalinux.img
```

`make_rootfs.sh` dựng toàn bộ userspace Alpine + app C, `build_boot.sh` đóng
gói kernel + initramfs + DTB vào Android boot header v2.

### 1.2 Nhánh Nova Native (không Alpine)

```sh
bash build/build_native_userspace.sh          # Rust -> out/native/release/
bash build/build_native_initramfs.sh           # -> out/native/initramfs-nova-native.cpio.lzma
bash build/build_native_boot.sh                # -> out/boot-nova-native.img (verify offline)

# Biến thể đầy đủ (GUI VQGraphies + SSH + hardware + Wi-Fi):
NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 \
NATIVE_INITRAMFS_OUT=$PWD/out/native/initramfs-nova-native-full.cpio.lzma \
    bash build/build_native_initramfs.sh
NATIVE_INITRAMFS=$PWD/out/native/initramfs-nova-native-full.cpio.lzma \
NATIVE_BOOT_OUT=$PWD/out/boot-nova-native-full.img \
    bash build/build_native_boot.sh
```

`build_native_boot.sh` tự kiểm tra header v2, cmdline và so ramdisk nhúng
byte-for-byte với initramfs trước khi ghi file.

## 2. Vào recovery

- **Đường đã kiểm chứng trên `violet`: tắt máy rồi giữ Volume Up + Power**
  tới khi recovery hiện. Đây là đường duy nhất hoạt động ổn định.
- Qua BCB từ hệ thống đang chạy (root) — **không dùng được trên bootloader của
  máy này** (2026-12-23: ghi đủ block 2048 B `boot-recovery` vào
  `/dev/mmcblk0p50` hai lần, reboot vẫn vào thẳng hệ thống; bootloader chỉ đọc
  phím khi khởi động):
  1. Sao lưu 2 KB đầu của `misc` (`/dev/mmcblk0p50`).
  2. Ghi một block 2048 byte bắt đầu bằng `boot-recovery`.
  3. `reboot -f` (lệnh `reboot` thường có thể bị bỏ qua trên máy này).
  4. Sau khi xong việc phải trả `misc` về 0 để không vào recovery lặp lại.

Khi recovery lên, máy tạo USB network: PC nhận `192.168.42.x`, điện thoại là
`192.168.42.1`, SSH `root` / `novalinux`.

> **Chép ảnh vào recovery:** recovery **không có `sftp-server`** nên `scp` thất
> bại (`/usr/lib/ssh/sftp-server: not found`). Dùng `ssh 'cat > /tmp/new-boot.img'`
> từ PC (busybox trong recovery có `cat`/`sha256sum`/`dd`).
> Hệ thống native sau khi flash **không có coreutils** (`ls`, `cat`, `sha256sum`,
> `dd`, `hostname` đều không có), nên đừng dò máy bằng `hostname`; kiểm tra
> bằng `[ -x /usr/bin/qeaf-extract ]` (có trên ảnh từ 2026-12-23) hoặc
> `/usr/bin/nova-recovery list-parts`.

## 3. Nạp ảnh qua recovery

Chuẩn bị trên PC (WSL):

```sh
IMG=$PWD/out/boot-nova-native-full.img
SHA=$(sha256sum "$IMG" | cut -d' ' -f1)
```

1. Chép ảnh sang `/tmp` của điện thoại (tmpfs ~2.7 GB):

```sh
cat "$IMG" | ssh root@192.168.42.1 'cat > /tmp/new-boot.img'
ssh root@192.168.42.1 "sha256sum /tmp/new-boot.img"   # phải bằng $SHA
```

2. Ghi + xác minh bằng công cụ recovery có sẵn:

```sh
ssh root@192.168.42.1 "flash-image boot /tmp/new-boot.img $SHA -y"
# hoặc:
ssh root@192.168.42.1 "dd if=/tmp/new-boot.img of=/dev/mmcblk0p76 bs=1M conv=fsync && sync"
ssh root@192.168.42.1 "head -c $(stat -c %s "$IMG") /dev/mmcblk0p76 | sha256sum"
```

3. Dọn: `rm /tmp/new-boot.img`, xoá BCB nếu đã set, `reboot`.

> **Quan trọng:** nếu vào recovery bằng BCB (`boot-recovery` trong `misc`), phải
> zero 2 KB đầu của `misc` trước khi reboot, nếu không bootloader sẽ vào lại
> recovery lần nữa:
> `dd if=/dev/zero of=/dev/mmcblk0p50 bs=2048 count=1 conv=fsync && sync`.

Phân vùng: `boot` = `mmcblk0p76`, `recovery` = `mmcblk0p77`,
`userdata` = `mmcblk0p87`, `misc` = `mmcblk0p50` (đọc bằng `gptnames`).

## 4. Tự động hoá qua MCP

`nova-mcp` (JSON-RPC 2.0, `tools/nova-ai`) phơi bảng tool dùng chung với
agent Nova AI. Hai tool phục vụ triển khai:

| Tool | Xác nhận | Hành vi |
|---|---|---|
| `exec` | có | Chạy lệnh shell, trả output (tối đa 8 KB, timeout). Dùng để gọi `auto.ps1`, `flash-image`, `nova-pkg`... |
| `flash_image` | có | Ghi ảnh ROM vào `boot`/`recovery` và đọc lại xác minh. Bắt buộc `sha256` 64 hex; ảnh phải trong `/opt/state/` hoặc `/tmp/`; từ chối mọi phân vùng khác. |

Ví dụ gọi `tools/call`:

```json
{"name":"flash_image","arguments":{
  "image":"/tmp/new-boot.img",
  "partition":"boot",
  "sha256":"<64 hex>"}}
```

Tool này chạy `dd ... conv=fsync`, `sync`, rồi đọc lại đúng số byte và so
SHA-256; sai hash là từ chối trước khi ghi. Không có đường nào cho MCP ghi
userdata/misc hay chạy khi chưa xác nhận.

Trên PC, `tools/auto.ps1 -Flash` làm trọn gói: build rootfs + boot image,
kiểm tra hash, đưa máy vào recovery và nạp.

## 5. Tự cập nhật từ hệ thống native

Console native (COM hoặc SSH) có:

```
flash <image> <boot|recovery> --yes   # ghi + verify read-back, chỉ boot/recovery
recovery                              # ghi BCB và reboot vào recovery
fastboot                              # reboot với lý do bootloader (best-effort)
```

Nhờ đó sau lần nạp đầu, các bản sau có thể cập nhật từ chính điện thoại.

## 6. Rollback

- Backup phân vùng trước khi thử( đã dùng): `D:\backups\violet-pre-nova-native-20261219-141354`
  gồm `boot-p76.img`, `recovery-p77.img`, `misc-p50.img` + `SHA256SUMS.txt`.
- Khôi phục từ recovery: chép ảnh vào `/tmp`, `dd` vào đúng phân vùng, đọc
  lại xác minh, reboot.
- Hoặc fastboot: `fastboot flash boot boot-p76.img`.
- Không bao giờ ghi `userdata` khi chưa có yêu cầu rõ ràng và backup.

## 7. Quy tắc an toàn

1. Chỉ ghi `boot`/`recovery` khi có xác nhận rõ ràng của người dùng.
2. Luôn có sha256 và bước đọc lại.
3. Giữ recovery cũ hoạt động tới khi có ảnh recovery mới đã test.
4. Không format/repartition userdata; mọi test dùng thư mục tạm hoặc ảnh loopback.
5. Không thêm Alpine vào nhánh native (`.agents/prompts/nova-native-no-alpine.md`).
