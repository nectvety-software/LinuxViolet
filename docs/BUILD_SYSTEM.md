# BUILD SYSTEM — NovaLinux (violet)

## 1. Môi trường hiện tại

| Thành phần | Giá trị |
|---|---|
| Host build | WSL Ubuntu (chạy `wsl bash ...`) |
| Toolchain | `aarch64-linux-gnu-gcc-12` |
| Kernel source | `/root/lineageos-src/kernel/xiaomi/sm6150` (ngoài repo) |
| Thư mục build | `/root/build` |
| Template boot | `/root/build/violet-ota/boot.img` + `dtb.img` |
| Firmware nguồn | `/mnt/d/os-system/Homo-OS/out/stock-firmware` |
| Python host | 3.x (paramiko cho `tools/ssh-exec.py`) |
| Rust (cho app QEAPP native) | `rustc` 1.100+ **và** target `aarch64-unknown-none`, `x86_64-unknown-none`. Dùng bởi `sdk/compiler/qenrust.py`; xem `docs/rust-qeapp-prompt.md` |

Không có container/CI; mọi bước là script bash chạy tay. Repo không chứa
kernel source, rootfs Alpine, hay firmware blob (trừ script tham chiếu đường
dẫn).

## 2. Các script hiện có

| Script | Đầu vào | Đầu ra | Ghi chú |
|---|---|---|---|
| `build/build_kernel.sh` | vendor defconfig + `kernel/novalinux.config` | `/root/build/violet-kernel/arch/arm64/boot/Image.gz` | Không chạy trong audit; artifact sẵn có |
| `build/make_rootfs.sh` | Alpine 3.25 minirootfs, apk, `rootfs-overlay`, `out/*` | `/root/build/initramfs.cpio.lzma` | Build luôn launcher, browser, camera, qeaf-run; nén LZMA để vừa giới hạn ramdisk |
| `build/build_boot.sh` | Image.gz + initramfs + dtb + template | `/root/build/out/boot-novalinux.img` | Android boot header v2 |
| `build/make_recovery.sh` | Alpine + `rootfs-overlay-recovery` | `/root/build/out/recovery-novalinux.img` | Nhúng SHA boot vào `/etc/recovery.conf` |
| `tools/build-ui.sh` | mã UI | `out/ui/nova-*` | Build nhanh để test/ deploy qua SSH |

Lưu ý: `make_rootfs.sh` dùng `set -euo pipefail`; khi gọi tự động **không**
pipe qua `tail`/`grep` mà không kiểm tra `PIPESTATUS`, vì exit code của lệnh
sau sẽ che lỗi.

## 3. Kết quả build trong audit (2026-12-10)

Đã chạy:

```sh
bash tools/build-ui.sh
bash build/make_rootfs.sh
bash build/build_boot.sh
```

Kết quả:

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash qua recovery, đọc lại khớp) | 49.065.984 B | `efe45240511468b9dd2b504103ac9a5726e295599c18ec8272324d6071a3705a` |
| `/root/build/initramfs.cpio.gz` | 29.530.520 B | `44351859e1d1c3ddfa6b72b61281a6c1460d43cbbbc08e869c244a0b2013f956` |
| `out/ui/nova-browser` | 1.646.744 B | `5e9dde36e98c61b12d0df14e00e56305cc8a559923eaec3f5f83799b222c62f3` |
| `out/ui/nova-launcher` | 926.400 B | `bd090efb52061ebc25638edc13aca01e9059708a2fe6114fd2be17d80f7442a6` |

Host preview browser cũng build/ chạy thành công (`out/preview`, ảnh PPM).
`build_kernel.sh` và `make_recovery.sh` **không** chạy lại trong audit;
`out/recovery-novalinux.img` hiện có ngày 2026-12-09.

Build lại sau khi bỏ card Battery (2026-12-10 15:03 UTC, không flash):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 49.065.984 B | `5136817da1935b2cc95bd86d57367db65545ab5b04dcd9b963c3aa5320ec75b8` |
| `/root/build/initramfs.cpio.gz` | 29.528.741 B | `7623ff9e6936216b029a84b0027d43513eecf30e82b1bcb57f75ebba39004d8a` |
| `out/ui/nova-launcher` | 926.400 B | `27eeb7b9fa316786005cd91bea9857113e06b29a7548f6f5f09c051fbd0e870f` |

Build lại sau khi thêm ảnh inline cho browser (2026-12-10 15:43 UTC, không flash):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 49.098.752 B | `4fd21767355f41e4ebc054955cbd8a46744bde7457f2a2d3a74d7de1258cff4e` |
| `/root/build/initramfs.cpio.gz` | 29.561.135 B | `567aa3b3c212a1fb4f89386e9bf1010bd9692beb1b1ff307413b1e00d08467b2` |
| `out/ui/nova-browser` | 1.712.312 B | `397a9dbfe11de24a6c34d4ed6b48586d9cd08aef046baffd491d125d1dbc4814` |
| `out/ui/nova-launcher` | 926.400 B | `a672733af293934aac7a20824362182fe534714e450d121e32d9156dd00d6c0f` |

Build lại UI sau khi thêm Gallery + chip screenshot (2026-12-11, chỉ `tools/build-ui.sh`,
**chưa** đóng gói rootfs/boot, chưa flash):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/ui/nova-launcher` | 991.984 B | `bddba72df941eb5ccea1b25884ce01f8f189f39e79eb8b03ce5ddd73b71402d2` |
| `out/ui/nova-browser` | 1.712.312 B | `397a9dbfe11de24a6c34d4ed6b48586d9cd08aef046baffd491d125d1dbc4814` |
| `out/ui/nova-camera` | 860.192 B | `bae7635a505d0f72e5cb2318edac6d71452f14a82025a5b2e3e9ef367b523120` |

Build lại toàn bộ sau khi thêm pinch-zoom cho Photo (2026-12-10 23:04 UTC,
đã flash; `make_rootfs.sh` tự biên dịch launcher/browser/camera nên rootfs
nhận bản mới, không phụ thuộc `out/ui`):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 49.135.616 B | `c2abbab136d6db603b9891826a37383795843a635fdc3acbd6aa17f722dddb24` |
| `/root/build/initramfs.cpio.gz` | 29.597.909 B | `7f682e8781f878a7d8cbcf9c6d32ab9ff07feea45ed04fe25773be6423457493` |
| `out/ui/nova-launcher` | 991.984 B | `c28737b85ee0200a4f33b036656948eaa911b0bc46c0c58b729650e72a454c9f` |
| `out/ui/nova-browser` | 1.712.312 B | `b783387a5deba12c28217b037bde784b778aa766a94ccaf826ff54497ee444df` |
| `out/ui/nova-camera` | 860.192 B | `bddc69673c85fd1bdce49229424376ec7b9753041b2361fed8ba1ad322d7d659` |

Lần chạy đầu của `make_rootfs.sh` với log đặt trong `out/` thoát 0 nhưng
không hề chạy (log rỗng, artifact giữ mtime cũ); chạy lại với log ở
`/root/mk.log` thì build đủ 485 dòng. Khi tự động hoá, nên kiểm tra mtime
hoặc hash của artifact thay vì chỉ tin exit code.

Flash tương ứng (2026-12-10 23:05 UTC, qua recovery): BCB
`boot-recovery` ở `misc`, ghi `boot` (p76, 64 MiB), recovery báo
`VERIFIED: boot (/dev/mmcblk0p76) written and read back byte for byte` +
sha256 `c2abbab1…`, trả `misc` về 0, reboot `violet-linux`; đọc lại
`/usr/bin/nova-launcher` hash `c28737b8…` khớp `/root/build/rootfs`
(bằng chứng trong `out/flash-pinch.log`).

Cảnh báo biên dịch còn tồn tại (không chặn): `system()` bị bỏ qua kết quả,
`snprintf` có thể cắt chuỗi ở một số buffer. Không có `-Werror`.

Flash gần nhất (2026-12-10 15:46 UTC, sau khi thêm ảnh inline cho browser):
`tools\auto.ps1 -Flash` build lại rootfs/boot, vào recovery bằng BCB tạm ở
`misc`, ghi `boot` (p76), recovery in `VERIFIED:` + sha256 đọc lại
`1b4364959d3062ce25b5f57fcb0585cb11fcc92136c6261268bd5b75b522e81b`, trả
`misc` về 0 và reboot về `violet-linux`; đọc lại qua SSH thấy
`/usr/bin/nova-browser` hash `397a9dbf…` và `/usr/bin/nova-launcher`
`a672733a…`, khớp với `out/ui`. Hash boot khác lần build tay `4fd21767…`
vì `auto.ps1` tạo lại initramfs (cpio không tất định).

Flash gần nhất (2026-12-11 05:25 UTC, tính năng "Use USB for"):
`tools\auto.ps1 -Flash` build lại rootfs/boot, BCB `boot-recovery` tạm ở
`misc`, ghi `boot` (p76) sha256 `3eecadd7…`, recovery in
`VERIFIED: boot (/dev/mmcblk0p76) written and read back byte for byte`,
trả `misc` về 0 và reboot `violet-linux`; SSH đọc lại
`/usr/bin/nova-launcher` `31fc4e07…` khớp, `/usr/bin/usb-mode` có trong
rootfs và `init` gọi `usb-mode boot` sau khi mount `/opt`. Chưa test chuyển
chế độ và truyền MTP thực tế trên máy.

Build rootfs/boot cho UI QEAFIVELS Fluent (2026-12-11 11:15 UTC, **chưa
flash** — máy còn kernel sống nhưng `usb0`/SSH không phản hồi, cần
power-cycle vật lý trước khi vào recovery):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 43.757.568 B | `0c187369c859c7f85cd4be999e0a86772a042201c610807fb9d68288bf94bede` |
| `/root/build/initramfs.cpio.lzma` | 24.220.392 B | `6dd02e5667b5eb873935169be01f9f200164b78dbef59e16364e8297f3a69f08` |
| `/root/build/rootfs/usr/bin/nova-launcher` | 992.112 B | `84e97df2f621f3790b9213d6e95b86ad10ad6838207305d2b578033fd6065041` |
| `/root/build/rootfs/usr/bin/nova-browser` | 1.712.440 B | `94bc882a4eefddaa3dffe29b9af59551703d0fdceef0c8f4755064fc0cc91317` |
| `/root/build/rootfs/usr/bin/nova-camera` | 860.320 B | `a6348141b9aa29cef47cd78f9ee4345c294d5c4d165510a907d8f975367f82cb` |

Launcher trong rootfs khớp `out/ui/nova-launcher` (`84e97df2…`). Bản boot
cũ `3eecadd7…` được giữ ở `out/boot-novalinux.prev.img`. Kế hoạch flash:
dùng đúng artifact trên (không build lại) theo luồng BCB `misc` →
recovery `flash-novalinux <sha> -y` → trả `misc` về 0 → reboot
`violet-linux` → so hash launcher qua SSH.

## 4. Khoảng trống so với yêu cầu

| Yêu cầu master plan | Hiện trạng |
|---|---|
| `./nova build kernel/firmware/rootfs/framework/ui/recovery/image/ota` | MISSING — chỉ có script bash rời |
| `./nova test unit/integration/hardware` | PARTIAL — có `tools/browser/test_js.c`, `tools/camera/test_avi.c`, `tools/qeaf/test-host.sh`; chưa có runner chung |
| `./nova package/verify` | MISSING — đóng gói app qua `make-repo.sh`/SKD ngoài repo |
| Build cache | MISSING — build lại từ đầu mỗi lần |
| Versioned artifacts | PARTIAL — file có timestamp/hash tay, không có manifest |
| Image verification tự động | PARTIAL — recovery xác minh khi flash; build không ký/tag |
| CI | MISSING |

## 5. Đề xuất CLI `nova` (chưa triển khai)

Giai đoạn đầu chỉ là wrapper gọi script hiện có, không thay hành vi:

```
nova build ui        -> tools/build-ui.sh
nova build rootfs    -> build/make_rootfs.sh (sau khi build ui)
nova build image     -> build/build_boot.sh
nova build recovery  -> build/make_recovery.sh
nova build kernel    -> build/build_kernel.sh
nova test unit       -> chạy test_js + test_avi + test-host.sh
nova verify          -> in SHA-256 các artifact, kiểm tra kích thước/hash
```

Yêu cầu trước khi thêm CLI:

- Giữ nguyên script cũ và exit code.
- Không tự flash; `nova build` chỉ tạo artifact.
- Ghi manifest `out/build-manifest.json` gồm git commit, thời điểm, hash.
- Không tuyên bố "build thành công" nếu chỉ có file tồn tại; phải kiểm tra
  kích thước/hash và (với UI) chạy preview.

## 6. Quy trình build tái lập tối thiểu

1. WSL có `aarch64-linux-gnu-gcc-12`, `openssl`, `cpio`, `python3`,
   `qemu` (nếu test host ARM).
2. `/root/build/dl` có Alpine 3.25 minirootfs + apk; `/root/build/wlan-pkgs`
   có wpa_supplicant/iw; `/root/build/bluez-pkgs` có BlueZ/DBus.
3. `/root/build/violet-ota` có `boot.img`, `dtb.img` gốc.
4. `/mnt/d/os-system/Homo-OS/out/stock-firmware` có WLAN + ADSP.
5. Chạy `make_rootfs.sh` rồi `build_boot.sh`; lưu hash; chỉ flash `boot`
   khi người dùng xác nhận.

Thiếu bất kỳ mục 2–4, script phải dừng rõ ràng; hiện WLAN thiếu thì chỉ cảnh
báo — cần siết lại khi có firmware manager.
