# BUILD SYSTEM — NovaLinux (violet)

> **Trạng thái chuyển đổi (2026-12-20):** nhánh `feature/rust-native-userspace`
> đã boot **Nova Native Userspace** (Rust) trên Redmi Note 7 Pro **không có
> Alpine** - xem `NOVA_NATIVE_ARCHITECTURE.md`. Tài liệu này mô tả nhánh
> legacy Alpine vẫn được giữ để rollback; **mọi phát triển mới phải theo**
> `.agents/prompts/nova-native-no-alpine.md`: không thêm Alpine vào nhánh
> native. Build native: `build/build_native_userspace.sh`,
> `build/build_native_initramfs.sh`, `build/build_native_boot.sh`.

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
| `build/make_rootfs.sh` | Alpine 3.25 minirootfs, apk, `rootfs-overlay`, `out/*` | `/root/build/initramfs.cpio.lzma` | Build luôn VQE shell (`nova-shell`), launcher, browser, camera, qeaf-run; cài font `Roboto.ttf` (nov-shell cần); nén LZMA để vừa giới hạn ramdisk |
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

Build rootfs/boot cho VQE shell `nova-shell` (2026-12-11) và **đã flash**
qua recovery (máy đã được power-cycle vào recovery):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 43.909.120 B | `7cb3cc926c2bbd866e9c168cd5a4017a6af9f66a6f4c6c332f5db172abf29950` |
| `/root/build/initramfs.cpio.lzma` | 24.374.204 B | `d9590333527d88d251dea89a71774b776beeddc2bde112088d43651bd5c1885d` |
| `/root/build/rootfs/usr/bin/nova-shell` | 925.784 B | `6acf31e999c8c1f2f075ce5e86aeca1ee62bec09b449de4dc27de0b33c1bd70b` |
| `out/ui/nova-shell` | 925.784 B | `6acf31e999c8c1f2f075ce5e86aeca1ee62bec09b449de4dc27de0b33c1bd70b` (khớp rootfs) |
| `/root/build/rootfs/usr/share/fonts/Roboto.ttf` | 157.232 B | — (nguồn `tools/ui-kit/fonts/Roboto-wd75.ttf`) |

`make_rootfs.sh` giờ build thêm `nova-shell` (VQE + `stb_truetype`, không
LVGL) và cài `Roboto.ttf` + license OFL; kiểm tra `usr/bin/nova-shell` và
`usr/share/fonts/Roboto.ttf` trước khi đóng gói. `init` chạy `nova-shell`
trước, chỉ rơi về `nova-launcher` khi shell thoát mã 0 (Settings →
**Nova launcher**). Khi build lần đầu phát hiện xung đột tên: `vqe_display.c`
tự typedef `timer_t`, trùng typedef POSIX của glibc khi compile bằng chuẩn
GNU mặc định — đã đổi thành `vqe_timer_slot_t`.

Bằng chứng flash (2026-12-11 ~21:20, thiết bị tự vào recovery sau
power-cycle; không set BCB lần này):

- Phục vụ `out/` tại `192.168.42.2:8000`, recovery tải
  `/boot-novalinux.img` (41,9 MiB) rồi kiểm SHA trước khi `dd`.
- Recovery in `VERIFIED: boot (/dev/mmcblk0p76) written and read back byte
  for byte` + `sha256 7cb3cc92…abf29950`, khớp artifact build.
- `misc` (mmcblk0p50) zeroed; reboot → SSH trả `violet-linux`.
- Đọc lại trên máy: `/usr/bin/nova-shell` `6acf31e9…c1bd70b` và
  `/usr/bin/nova-launcher` `84e97df2…d6065041`, khớp `/root/build/rootfs`.
  Font `/usr/share/fonts/Roboto.ttf` 157.232 B có mặt.
- `pgrep -a nova-shell` → `/usr/bin/nova-shell` (PID 677);
  `/tmp/shell.log` = `drm: conn=28 crtc=108 mode=1080x2340x60x183257` +
  `flip: ok`. `nova-launcher` không chạy (fallback không kích hoạt).
  Chưa có ảnh chụp màn hình thật của VQE shell (shell chưa có kênh debug
  `frame.ppm`); bằng chứng hiển thị là modeset + page flip OK.
- Ảnh cũ trước flash giữ ở `out/boot-novalinux.prev.img`
  (`0c187369…94bede`, bản đã flash 11:15) để rollback.

### 3.1. Bản build sửa stride (2026-12-11, chưa flash)

Sau lần flash trên, màn hình vẫn bị nhiễu dù modeset/flip OK: DRM dumb buffer
có **pitch được padding** — đo trên máy `stride=1088` px trong khi rộng
1080 px. VQE giả định pitch = width nên ghi lệch từng hàng; `present()` lại
copy từng hàng vào `nv_fb()->mem` nên càng lệch. Đã sửa tận gốc:

- `vqe_canvas_t` thêm `stride`; `vqe__canvas_set_stride()`; mọi ghi pixel
  (`put_px`, `canvas_fill`) dùng `y * stride + x`.
- `vqe_display_t` thêm `stride`; `vqe_display_set_fb_stride()`; shell gọi
  `vqe_display_set_fb_stride(disp, nv_fb()->mem, nv_fb()->stride/4)` và VQE
  vẽ thẳng vào scanout (bỏ copy tự trùng khi `fb == mem`).
- `nova-shell` thêm kênh debug `/opt/state/debug`: `cmd` (`tap X Y`,
  `screen lock|home|apps|control|recents|settings`, `swipe up|down|...`) và
  `want_frame` → `frame.ppm` (P6 1080×2340) đọc từ frame vừa present;
  lệnh debug được tính là input (đánh thức màn đang tắt theo timeout).
- Đồng bộ ngược engine đã sửa (kèm UTF-8 glyph cache, image node) vào thư
  viện gốc `LibraryS/VQGraphies/engine`; thư viện build lại và
  `./build.sh check` qua **317/317** kiểm tra. Sửa thêm lỗi build sẵn có của
  qeaf (`qeaf_slider_t.min/max`, `stdio.h` cho `snprintf`, chữ ký
  `vqe_checkbox` 4 tham số).

Artifact build lại (staged, **chưa flash**):

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` | 43.909.120 B | `97335ea195f42aedc984dddbcc213428a6bf3bb9efe629a0c4b972992291280b` |
| `out/boot-novalinux.prev.img` (bản đã flash ở trên) | 43.909.120 B | `7cb3cc926c2bbd866e9c168cd5a4017a6af9f66a6f4c6c332f5db172abf29950` |
| `/root/build/rootfs/usr/bin/nova-shell` | 925.784 B | `db9640b8fb0169ca032479f9e692cd08d3355b78534ee38ccb21a71965717da5` |
| `out/ui/nova-shell` | 925.784 B | `db9640b8fb0169ca032479f9e692cd08d3355b78534ee38ccb21a71965717da5` (khớp rootfs) |
| `/root/build/initramfs.cpio.lzma` | 24.373.619 B | `c3f2681c8b87e389d7164497df4805718332c81193967b19a0721780407ec3aa` |

Bằng chứng sửa lỗi (chạy binary mới tạm thời trong RAM qua SSH, chưa ghi
partition): `frame.ppm` của lock/home/control/settings khớp host — lock
các dải sáng 1000–1100/1100–1200 px lần lượt 2218/4799 (host 2541/4285),
Home dock `#80b8f8`, Control `#252a32` 58,74% + accent `#4c8dff`, log
`stride=1088`. Flash bản này cần xác nhận của người dùng; nếu không, reboot
sẽ quay lại ảnh cũ `7cb3cc92…`.

### 3.2. Bản build UI Homo-OS (2026-12-11, **đã flash**)

Shell dựng lại Home/khoá/status bar/app drawer theo số đo
`Homo-OS/homo/framework/ui/ios_metrics.c` (canvas 390×844 → `hw()/hh()`),
vẫn render bằng VQGraphies, **không LVGL** (chi tiết `docs/ui.md` §15.1).
Bản `97335ea1…` (3.1) và bản icon `29d9853a…` chưa từng flash; bản dưới
đây thay thế:

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 43.913.216 B | `1e80134a2678a7d68486f16c92866220347e58f57fec431baed7dbd1d949bf92` |
| `out/boot-novalinux.prev.img` (bản đang chạy trước flash) | 43.909.120 B | `7cb3cc926c2bbd866e9c168cd5a4017a6af9f66a6f4c6c332f5db172abf29950` |
| `/root/build/initramfs.cpio.lzma` | 24.375.905 B | `985546d04d718c3293077befe5139dfc6cdcdae933dca653a44b9891cb34f40e` |
| `/root/build/rootfs/usr/bin/nova-shell` | 925.784 B | `a2d82e99fabf0f8b3848e69d864a5e2e0b9f59a55e843cb31e8930f025f42105` |
| `out/ui/nova-shell` | 925.784 B | `a2d82e99…25f42105` (khớp rootfs và máy) |
| `/root/build/rootfs/usr/bin/nova-launcher` | — | `a11517d98ed5c17658834984cf595fa617380c91951165fab142cd22068f671c` (khớp `out/ui` và máy) |

Quy trình thực hiện (thủ công, không dùng `auto.ps1 -Flash` để khỏi ghi đè
`prev` đang giữ ảnh chạy):

1. Build `tools/build-ui.sh` + `build/make_rootfs.sh` + `build/build_boot.sh`
   (exit 0).
2. Sao `out/boot-novalinux.img` = ảnh build `1e80134a…`; `prev` giữ nguyên
   `7cb3cc92…`; `out/ui/nova-shell` = binary trong rootfs.
3. BCB: backup `misc` (p50, 2 KiB) → ghi `boot-recovery` → đọc lại đúng
   13 byte → `reboot -f`; máy lên `violet-recovery`.
4. Phục vụ `out/` tại `192.168.42.2:8000`, chạy
   `flash-novalinux 1e80134a… -y`: recovery in `VERIFIED: boot
   (/dev/mmcblk0p76) written and read back byte for byte` +
   `sha256 1e80134a…d949bf92`.
5. Zero `misc`, `reboot -f`; SSH trả `violet-linux`.
6. Kiểm trên máy: `/usr/bin/nova-shell` `a2d82e99…`,
   `/usr/bin/nova-launcher` `a11517d9…`; `pgrep` → PID 681; `/tmp/shell.log`
   `drm: conn=28 crtc=108 mode=1080x2340x60` + `flip: ok`.
7. Ảnh thật qua kênh debug: `echo "screen home" > /opt/state/debug/cmd` rồi
   `touch want_frame` → `out/frame-device.ppm` (1080×2340). Đo: dock kính
   `(128,181,238)` ≈ trắng 37% trên wallpaper; icon app duy nhất
   (`org.vqeaf.codeeditor`) tint hồng `(183,70,129)` ở lưới và dock; status
   bar có giờ/wifi/pin (ink 353/1639/1225 px); home bar `(212,231,251)` tại
   y≈2305; viền tile bo đều (row 230: 86–230, row 300: 76–241, row 370:
   84–232) — không shear, stride đúng.

Rollback: flash lại `out/boot-novalinux.prev.img` (`7cb3cc92…`) theo cùng
luồng recovery nếu bản mới có lỗi; `restore-lineage` vẫn giữ nguyên.

### 3.3. Bản build trả lại app hệ thống (2026-12-11, **đã flash**)

Sau 3.2, Home chỉ còn app trong `/opt/apps` vì shell không biết các app
hệ thống của launcher cũ. Đã chèn 11 built-in (Phone, Messages, Camera,
Gallery, Browser, Settings, Files, Music, Assistant, Wi-Fi, Recent), bàn
giao qua `NOVA_START` cho launcher, thêm dòng **Nova shell** trong
Settings launcher (chi tiết `docs/ui.md` §15.2).

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 43.913.216 B | `f9e3008400da5b7c197e8c1c8ec0929e1bf8de0038b541800b50838951c27509` |
| `out/boot-novalinux.prev.img` (rollback) | 43.909.120 B | `7cb3cc926c2bbd866e9c168cd5a4017a6af9f66a6f4c6c332f5db172abf29950` |
| `/root/build/initramfs.cpio.lzma` | 24.376.331 B | `1f4f9512699cd690f68bf17dd749a62660cbbdb27a22470c23a92e60f4095603` |
| `/root/build/rootfs/usr/bin/nova-shell` = `out/ui` | 925.784 B | `34fd83482627a105150556a45770d129f2f2c0d97bc3650678da7f46894734ba` |
| `/root/build/rootfs/usr/bin/nova-launcher` = `out/ui` | 1.057.648 B | `49751367121f31dd6e818528d35d96482e3a4445ae4bfc7e2beb37872649b323` |

Flash: backup `misc` (p50) → BCB `boot-recovery` (đọc lại đúng) → reboot →
`flash-novalinux f9e30084… -y` → recovery `VERIFIED: boot
(/dev/mmcblk0p76) written and read back byte for byte` + sha `f9e30084…` →
zero `misc` → reboot.

Kiểm trên máy: `/usr/bin/nova-shell` `34fd8348…` (PID 684),
`/usr/bin/nova-launcher` `49751367…`; log `drm…1080x2340x60` + `flip: ok`.
Ảnh Home thật (`out/frame-device.ppm`): 12 tile = 11 built-in + app cài —
phone `(30,137,69)`, messages `(26,112,226)`, camera `(90,97,108)`,
gallery/browser glyph trắng, settings `(90,98,109)`, files `(24,104,219)`,
music `(202,51,47)`, assistant `(121,88,198)`/glyph trắng, wifi
`(41,139,168)`, recents `(121,88,198)`, codeeditor `(183,71,131)`; dock
browser/camera/files/settings đủ, kính `(128,181,238)`, home bar
`(212,231,251)`, status bar giờ/pin có ink.

### 3.4. Bản build sửa kẹt giao diện cũ + phím nguồn (2026-12-11, **đã flash**)

Lỗi: mở Wi-Fi/Files/Gallery/Music/Trợ lý từ shell Fluent sẽ `exec`
`nova-launcher` với `NOVA_START=<id>`; launcher cũ mở đúng màn hình nhưng
không bao giờ thoát, nên `nova-launcher` giữ DRM và người dùng kẹt ở giao
diện cũ (`nova-shell` chỉ ngồi chờ trong `waitpid`).

Sửa:
- `launcher.c`: khi có `NOVA_START` → `guest_mode=1`; gesture Home/Recents
  (và mọi chuyển về `SCR_HOME`/`SCR_LOCK` sau Back) ghi `after_app` rồi
  `exit(0)`, trả DRM cho shell. Chế độ launcher bình thường không đổi.
- `nova-shell.c`: xử lý `NV_EV_KEY` code 116 (KEY_POWER) → tắt backlight,
  `sync()`, `nv_ui_release()`, `reboot(RB_POWER_OFF)` — tắt nguồn thật,
  không quay lại launcher/khởi động lại. Phím vẫn được chuyển qua bước
  đánh thức màn hình trước khi xử lý.

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 43.913.216 B | `4cfd5d8297390313a162006d3470efab867aeed6f6d5b75d61e6e89f69d1724a` |
| `out/boot-novalinux.f9e30084.img` (rollback gần nhất) | 43.913.216 B | `f9e30084…51c27509` |
| `/root/build/initramfs.cpio.lzma` | 24.378.971 B | `4cf78a6baab2523de33b0c3fba69c8f9f1250465df8e326157552a5863ab52ab` |
| `rootfs/usr/bin/nova-shell` = `out/ui` | 925.784 B | `5da63ca9b20706d64236dfa4dae6202b1d2dff76d77c59a41aedd17d02be620e` |
| `rootfs/usr/bin/nova-launcher` = `out/ui` | 1.057.648 B | `053f1ac5e34d48c727395c34ce12db8748d9dc6860c7cbfb495e507b54959dba` |

Flash: backup `misc` (p50) → BCB `boot-recovery` (đọc lại đúng 13 byte) →
reboot → `flash-novalinux 4cfd5d82… -y` → recovery `VERIFIED: boot
(/dev/mmcblk0p76) written and read back byte for byte` + sha `4cfd5d82…` →
zero `misc` → reboot.

Kiểm trên máy (`violet-linux`): hai binary khớp hash mới; chỉ còn
`nova-shell` (PID 680, không còn `nova-launcher`); log `drm…1080x2340x60` +
`flip: ok`. Test vòng bàn giao qua kênh debug: `tap 413 894` (tile Wi-Fi)
→ `nova-launcher` PID 897 với `NOVA_START=wifi`; `swipe home` → launcher
thoát, shell `nv_ui_init` lại (thêm cặp `drm`/`flip` trong `/tmp/shell.log`),
`after_app` được shell đọc và xoá; ảnh chụp `out/frame-device2.ppm`:
kính dock `(129,182,239)`, home bar `(212,231,251)`, tile phone
`(30,137,69)` — đúng Home Fluent.

### 3.5. Icon Material Icons + căn giữa quang học (2026-12-11/12, **đã flash**)

Icon pixel-art cũ của shell (vẽ từ `shell_icons.c` bằng các nét thủ công)
được thay bằng glyph font **Material Icons** của Google Fonts
(<https://fonts.google.com/icons>), giấy phép Apache 2.0.

Font:
- `tools/ui-kit/fonts/MaterialIcons-Regular.ttf` (356.840 B,
  SHA-256 `ef149f08bdd2ff09a4e2c8573476b7b0f3fbb15b623954ade59899e7175bedda`)
  + `MaterialIcons-LICENSE.txt`; cài vào rootfs
  `usr/share/fonts/MaterialIcons.ttf` + `usr/share/doc/nova/`.
- Metrics: upem 512, ascent 512, descent 0; glyph đã được font đặt quang
  học quanh y=256, nên chỉ cần căn theo hộp mực (ink box) của glyph.

Code:
- `vqe_font_glyph_box()` / `vqe_font_ascent()` mở public API trong
  `vqe.h`/`vqe_font.c` để đọc `xoff/yoff/w/h` của glyph sau khi load.
- `shell_icons.c`: bảng tên → codepoint PUA (files `e2c7`, camera `e412`,
  gallery `e413`, music `e405`, terminal `eb8e`, settings `e8b8`, weather
  `e430`, apps `e5c3`, store `ea12`, lock `e897`, power `e8ac`, wifi
  `e63e`, bluetooth `e1a7`, assistant `f06c`, …); `shell_icon_cp()` +
  `shell_icon_cp_for_app()` (khớp mờ theo tên app, mặc định `e5c3`).
- `shell_core.c`: cache font icon riêng (`shell_icon_font(px)`, tối đa 8
  cỡ) từ `NOVA_ICON_FONT_FILE`, khai báo macro trong `build-ui.sh`,
  `make_rootfs.sh`, `preview.sh`.
- `shell_screens.c`: `icon_at()` tính pen theo tâm hộp mực:
  `penx = x + size/2 - xoff - gw/2`, `baseline = y + size/2 - yoff - gh/2`,
  rồi đặt label đúng `gw×gh`; dùng cho status bar, lock, app tile, dock,
  quick tile, độ sáng, recents.
- Quick tile dùng đúng ngữ nghĩa wifi/bluetooth/flashlight/rotate/theme/
  assistant (trước đó có tile lấy nhầm icon); recents: đĩa SDP(38) bo
  SDP(11), glyph 5/8 đĩa, căn giữa cả hai trục.

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.064.768 B | `044e9649b6b07ea09e326b7a9b34d506013764e1b173464f226b08096cb3200e` |
| `out/boot-novalinux.4cfd5d82.img` (rollback gần nhất) | 43.913.216 B | `4cfd5d82…f69d1724a` |
| `/root/build/initramfs.cpio.lzma` | 24.530.784 B | `3329675e214cb185dee0a162195f28f9e018e0e785d93986f2eca839abccaf9d` |
| `rootfs/usr/bin/nova-shell` = `out/ui` | 925.784 B | `d2aa840c0a30751b3c06a133d05edec24dd403f32fb931be0081141aa109e83e` |
| `rootfs/usr/bin/nova-launcher` = `out/ui` | 1.057.648 B | `053f1ac5e34d48c727395c34ce12db8748d9dc6860c7cbfb495e507b54959dba` |
| `rootfs/usr/share/fonts/MaterialIcons.ttf` | 356.840 B | `ef149f08bdd2ff09a4e2c8573476b7b0f3fbb15b623954ade59899e7175bedda` |

Flash: backup `misc` (p50) → BCB `boot-recovery` → reboot → recovery
`flash-novalinux 044e9649… -y` → `VERIFIED: boot (/dev/mmcblk0p76)
written and read back byte for byte` + sha `044e9649…` → zero `misc` →
reboot.

Kiểm trên máy: `nova-shell` `d2aa840c…`, `MaterialIcons.ttf`
`ef149f08…`; chỉ còn `nova-shell` (PID 682). Ảnh chụp qua kênh debug
`out/frame-material.ppm` (Home) và `out/frame-material-control.ppm`
(Control): tâm hộp mực của từng glyph nằm trong ±1 px so với tâm ô/đĩa;
4 tile Control có tâm 155/412/667/924 px, glyph căn giữa cả hai trục;
dock/recents đĩa tròn giữ nguyên, icon trắng 5/8 đường kính.

Rollback: `out/boot-novalinux.4cfd5d82.img` (bản 3.4).

### 3.6. Đa nhiệm thật + hiệu ứng mở/đóng app kiểu Homo-OS (2026-12-12, **đã flash**)

Lỗi: đóng/mở app bị tối ~1 giây vì shell nhả DRM rồi chờ, trong khi app
con khởi tạo nguội (libc, font, launcher) và tự bật DRM/modeset ra khung
đen trước khi vẽ khung đầu tiên.

Sửa:
- Chuyển cảnh do shell vẽ thẳng vào back buffer scanout (`nova-shell.c`):
  `shell_anim_open()` chụp màn hình đóng băng (`tsnap`), rồi thẻ trắng bo
  góc mọc từ tâm icon được chạm ra toàn màn hình 320 ms ease-out-cubic
  (`fill_card` + `anim_run`); `shell_anim_close()` co ngược 240 ms.
- `drm_init` (`nova-ui.c`) `memset(mem, 0xFF)` cả hai dumb buffer trước
  `SETCRTC`, nên modeset của bất kỳ tiến trình nào cũng phát khung trắng
  thay vì đen.
- Gate pipe: shell fork app job-aware trước, app đọc 1 byte từ
  `NOVA_HANDOFF_FD` trước `nv_ui_init`; shell vẽ animation, `nv_ui_release`
  rồi ghi pipe — app khởi tạo chồng lấp thời gian animation và không tranh
  DRM với shell.
- Đa nhiệm: `shell_jobs[MAX_JOBS=4]` (`shell_internal.h`); app job-aware
  (`nova-launcher`, `nova-browser`) khi nhận Home/Recents ghi `after_app`,
  `nv_ui_release`, `raise(SIGSTOP)`. Shell `waitpid(..., WUNTRACED)` phân
  biệt treo (giữ job) với thoát (gỡ job). Recents hiện job trước, phụ đề
  "Đang chạy"; chạm thẻ → `shell_anim_open` + release + `SIGCONT`; nút × →
  `SIGKILL` + reap; quá 4 job → kill job cũ nhất. Camera vẫn exit-only để
  tránh treo cảm biến.

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.142.592 B | `33118304df99784386801b7b2b27b400b9209ec58592861f47e37f05c47a37d5` |
| `out/boot-novalinux.live.efc77777.img` (dump toàn bộ boot trước flash) | 67.108.864 B | `efc77777008ff34b2f70a219fdb06d7a4e3ae30e6f8b97610cc9d92aa42c8ae5` |
| `out/boot-novalinux.044e9649.img` (rollback, bản 3.5) | 44.064.768 B | `044e9649b6b07ea09e326b7a9b34d506013764e1b173464f226b08096cb3200e` |
| `/root/build/initramfs.cpio.lzma` | 24.604.975 B | `74b175f6b03eabccd49cfab154ebcfe65ce68fe70b15bf9ddfbcb3d4e348be26` |
| `rootfs/usr/bin/nova-shell` = `out/ui` | 925.800 B | `0034f2abe2b826514f753889abb5164931fde1b8919ea74ff2d50a390c1962c7` |
| `rootfs/usr/bin/nova-launcher` = `out/ui` | 992.128 B | `8fd3017a55b8d96b748264c496513feabeefa214e7ef40d87eeb667636c7238c` |
| `rootfs/usr/bin/nova-browser` = `out/ui` | 1.712.440 B | `72c7dc4b07c140b6e13ba7c96cb17d4a6d41e367a53b0cad09d9c8dd47a5e1db` |

Flash: backup `misc` (p50, 2 KiB) + dump toàn bộ `boot`; BCB
`boot-recovery`; reboot; recovery `flash-novalinux 33118304… -y` →
`VERIFIED: boot (/dev/mmcblk0p76) written and read back byte for byte` +
sha `33118304…`; zero `misc`; reboot.

Kiểm trên máy:
- `nova-shell` `0034f2ab…` (PID 682), `nova-launcher` `8fd3017a…`,
  `nova-browser` `72c7dc4b…`.
- Mở app → job với `NOVA_SHELL_JOB=1`, `NOVA_START=wifi`; Home → launcher
  `State: T (stopped)`, shell đọc `after_app`, `drm:` init lại. Chạm thẻ
  Recents → launcher `State: S`, log có `drm:` init (resume). Home lại →
  `T`. Chạm × → tiến trình job biến mất (SIGKILL + reap).
- Ảnh qua kênh debug: `out/frame-recents.ppm` (Recents, 2 job): thẻ đầu
  đĩa teal (42,134,157) + glyph trắng, phụ đề "Đang chạy" đúng màu
  `P->good` (83,214,146) 614 px; thẻ gallery đĩa (31,133,62) cũng "Đang
  chạy"; recent thường đĩa (184,81,61) không có phụ đề xanh.
  `out/frame-recents2.ppm` (sau khi × thẻ wifi): thẻ đầu là gallery, không
  còn đĩa teal.
- Lưu ý khi test: kênh `/opt/state/debug/cmd` dùng chung cho shell và app
  đang foreground; panel tắt sau 60 s thì lệnh đầu tiên chỉ đánh thức,
  nên gửi lệnh đánh thức trước lệnh cần kiểm. Ảnh `frame.ppm` lấy từ
  buffer shell trình bày lần cuối, chỉ đáng tin khi shell đang foreground
  (app đang treo).

Rollback: `out/boot-novalinux.044e9649.img` (bản 3.5) hoặc
`out/boot-novalinux.live.efc77777.img` (dump trước flash).

### 3.7. Browser: Chrome UI, download, volume HUD; sound card tự nạp ADSP (2026-12-14, **đã flash**)

- `rootfs-overlay/init` nạp ADSP qua `/sys/kernel/boot_adsp/boot` trước
  `audio-probe` → soundcard `0 [sm6150idpsndcar]` tự đăng ký mỗi lần boot;
  `/usr/bin/audio-route` áp route tai nghe WCD937x (PCM `RUNNING`).
- `volume-set` (mới): softvol `SoftMaster` trên PCM mặc định
  (`/etc/asound.conf`) + gain PA tai nghe; shell/browser/launcher dùng chung.
  Shell đọc lại `/opt/state/volume` trước mỗi lần tăng/giảm
  (`shell_volume_step`) vì browser/launcher cũng ghi file này.
- Browser: volume HUD kiểu Android khi bấm phím cứng, context menu nhấn giữ
  (QEAF-style card), favicon thật cho thẻ tab, download (menu "Tải xuống",
  lưu `/opt/state/Downloads`), pinch zoom, viewport mobile 360×700 CSS.
- Shell: `after_app=control` → `S_CONTROL`; `last_input` được đặt lại sau khi
  app trả quyền về shell để idle timer không tắt màn hình ngay sau gesture
  HOME/RECENTS.
- Hiệu năng cuộn: blit tách 2 chiều + bảng cột, input không chờ CDP ack,
  chỉ decode frame mới nhất (`docs/browser.md`, `docs/audio.md`).

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.855.296 B | `0edeacba1322091dee2e94aceb8e5a94d64a458b70765078521885227a2230c7` |
| `out/boot-novalinux.prev.img` (bản 3.6.1 đã flash trước đó) | 44.855.296 B | `2336135e89f6d5ea0101c01b33234f45826d114f5c88b5e14fdb3b8638ee30fd` |
| `/root/build/initramfs.cpio.lzma` | 25.319.016 B | `baefbe99a371dca47f9a1871c0d17ea683af2c4bec26283cff3069e998d572dd` |
| `rootfs/usr/bin/nova-shell` | 1.057.616 B | `674a258b253069d7b75ec38be0d69de813f7b20529e2e2b213784968c48493f5` |
| `rootfs/usr/bin/nova-browser` | 1.584.112 B | `4c5e25a6bd0c6942df8ae552b723ce877c9ae56ba549aec7204130d177d84330` |
| `rootfs/usr/bin/volume-set` | 737 B | `80e5f6da8b97e3074b597fe809b425b047ca1e6efc739e6479bbf5cb88061395` |

Flash: BCB `boot-recovery` ở `misc` (p50) → reboot → recovery
`flash-novalinux 0edeacba… -y` → `VERIFIED: boot (/dev/mmcblk0p76) written
and read back byte for byte` + sha khớp → zero `misc` → reboot.

Kiểm trên máy: hash `nova-shell`/`nova-browser`/`volume-set` khớp bản build;
`/proc/asound/cards` có card 0 ngay sau boot; phím cứng đổi `SoftMaster` +
`HPHL Volume` và hiện HUD dọc; kéo cạnh trên trong browser → shell
`screen=3`; vuốt cạnh đáy (touch thật qua `/dev/uinput`) → browser `T`,
shell Home/Recents; sau gesture và 2 phút duyệt web, backlight vẫn 3999
(không tắt màn hình).

### 3.8. Âm lượng hệ điều hành dùng chung, cài `.qeapp`, Tệp ghim Downloads (2026-12-14, **đã flash**)

- `nova-ui` có overlay âm lượng chung (`nv_volume_key/tick/draw/level`): browser
  và shell cùng vẽ một thanh dọc; nhấn giữ phím cứng tự trượt (bước đầu 400 ms,
  sau 80 ms), nhả phím mới áp mixer để không nghẽn vì spawn tiến trình.
- `volume-set` áp thêm gain `Voice Rx Gain`/`Voip Rx Gain` (nghe gọi) và dùng
  `tinymix SoftMaster` vì `amixer` không mở được mixer trên máy này.
- Ứng dụng Tệp ghim `/opt/state/nova-browser/Downloads` và
  `/opt/state/Downloads` vào Yêu thích (`seed_download_fav`), chạm tệp
  `.qeapp`/`.vqea` mở hộp thoại cài đặt (`qeaf-install`); danh sách Tải xuống
  của browser cũng cài khi chạm.
- Tài liệu: `docs/downloads.md` (hướng dẫn app có download + cài gói).

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.855.296 B | `67bdf5b9aa74b6fffb8a63c5e81eb71da30eb1445e680e763920849af997a6d3` |
| `out/boot-novalinux.prev.img` (bản 3.7) | 44.855.296 B | `32c6998d27bb30c8ca0e73087acb05a184c23805dc94ab94323e39411662eb41` |
| `/root/build/initramfs.cpio.lzma` | 25.330.175 B | `aa3f7da45cf3828e5043fd450b980f9ea387d8fe93b843b6b5e88577a1c9dd41` |
| `rootfs/usr/bin/nova-shell` | 1.057.616 B | `350d21a494a3c7db787f98016a286b3c42c7fd77773067e30aa2a4577de6cc7a` |
| `rootfs/usr/bin/nova-browser` | 1.584.128 B | `d5a602faef9c24ad2c58a4bfaa6b5f43e9508f4f334be5464973752129517bc0` |
| `rootfs/usr/bin/nova-files` | 860.256 B | `db5380bfdfcebcca3d218737ce379e64966967d22f361049b116d777b02eed25` |
| `rootfs/usr/bin/volume-set` | 1.136 B | `6afa266a55aab20a04a7d1edca539e6223de643d2d06f9fadead0ef165a45183` |

Flash qua recovery: `VERIFIED: boot (/dev/mmcblk0p76) written and read back
byte for byte` + sha `67bdf5b9…`; `misc` trả 0; máy về `violet-linux`; hash
shell/browser/files/volume-set trên máy khớp bản build. Trên máy:
`qeaf-install …/neon-files.qeapp` → `INSTALL-OK org.vqeaf.neon-files`; Yêu
thích của Tệp chứa 2 thư mục Downloads.

### 3.9. Tệp: tab Tải xuống, cuộn có animation, màn hình cài `.qeapp` (2026-12-14, **đã flash**)

- `nova-files`: thanh điều hướng 5 mục thêm **Tải xuống** (đọc thư mục lưu từ
  `settings` của browser, fallback `/opt/state/Downloads`); vuốt nửa trang
  được animate ease-out 220 ms và kéo 1:1 sau khi giữ (`NV_EV_DRAG`).
- Trình cài đặt trong Tệp (`M_INSTALL`): icon, tên gói, phiên bản, dung lượng,
  loại gói, thanh tiến trình, checklist 5 bước, nút Huỷ (SIGTERM) / Cài đặt;
  tiến trình đọc trực tiếp pipe của `qeaf-install`.
- `qeaf-install`: in `META version=… size=… type=…` và
  `STAGE verify|structure|extract|register|finalize`; `app.conf` có thêm
  `VERSION=`.

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.855.296 B | `ae7ff3f1e9429d9d0d7246175daad0c53c88b04ba5497a33bf3d3c3a2a937c0b` |
| `out/boot-novalinux.prev.img` (bản 3.8) | 44.855.296 B | `67bdf5b9aa74b6fffb8a63c5e81eb71da30eb1445e680e763920849af997a6d3` |
| `/root/build/initramfs.cpio.lzma` | 25.333.741 B | `43b6c38aa62f2959833c9832828f504a6d88b099409d844741806fe2656562f7` |
| `rootfs/usr/bin/nova-files` | 892.016 B | `e8129752d46ddc8922586a1f711822ecb6bfd9d58a4e0b2722f0443970e7e1c1` |
| `rootfs/usr/bin/qeaf-install` | 2.507 B | `43a5f22cdf29d46a4743ecbdf376a403d8eb6b87a1e83454a82fee6103295266` |

Kiểm trên máy: tab Tải xuống active (pill accent ở ô 1), chạm tệp
`neon-files.qeapp` → màn hình cài đặt → "Cài đặt" → `INSTALL-OK`, app.conf có
`VERSION=1.0.0`.

### 3.10. Tệp: menu nhấn giữ QEAF; trình duyệt: vuốt xuống làm mới (2026-12-14, **đã flash**)

- `nova-files`: nhấn giữ một mục mở context menu QEAF nổi tại điểm chạm
  (Di chuyển / Đổi tên / Xoá / Sao chép-Dán / Yêu thích / Nén tệp / Chi tiết).
  Đổi tên và Di chuyển dùng màn hình nhập liệu với bàn phím hệ điều hành
  (`nova-kb`); Xoá có hộp xác nhận; Nén chạy `tar czf` qua `execlp`.
- `nova-browser`: vuốt xuống khi trang ở đầu → `Page.reload` (pull-to-refresh).
- Kiểm chứng trên máy: chạm thật qua `/dev/uinput`, giữ 800 ms trên tệp
  `neon-files.qeapp` → menu hiện, chọn "Yêu thích" → `/opt/state/files_favorites`
  thêm đường dẫn tệp; chọn "Đổi tên" → màn hình nhập + bàn phím OS vẽ đúng.

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.855.296 B | `8e949853af3678fca9b9867d4b9c5a69ccbc1c1e0457093e0aabe884c0b65dbd` |
| `out/boot-novalinux.prev.img` (bản 3.9) | 44.855.296 B | `ae7ff3f1e9429d9d0d7246175daad0c53c88b04ba5497a33bf3d3c3a2a937c0b` |
| `/root/build/initramfs.cpio.lzma` | 25.342.765 B | `83a0929878c6006b9cd033f6766c2a9b284cde82f4c18dea7445e2e613f4ed50` |
| `rootfs/usr/bin/nova-files` | 860.320 B | `c425006e87f69ce236b2c196f824f58f63a375880885b9d8e9b07aeb91a5e522` |
| `rootfs/usr/bin/nova-browser` | 1.584.128 B | `d3386d3b23e08319a66a0167c69c2325631aa38d5ad0762d02ef1c86447b4a15` |

### 3.11. Tệp: status bar luôn trên cùng; nhãn icon màn hình chính lớn hơn (2026-12-14, **đã flash**)

- `nova-files`: app bar vẽ từ y=0 nên che status bar; `draw()` vẽ
  `draw_status()` sau cùng. Kiểm chứng: dải 0..72px có 2535 điểm "ink"
  (đồng hồ, pin, wifi, sóng) so với 143 ở dải app bar.
- `nova-shell-vq`: nhãn icon ở lưới màn hình chính tăng 12 → 14 đơn vị thiết kế
  (33 → 38 px).

| Artifact | Kích thước | SHA-256 |
|---|---|---|
| `out/boot-novalinux.img` (đã flash, đọc lại khớp) | 44.855.296 B | `cea17ac1bb27d34c159125bf644af99c3842af7c61dd26ffaf0f9dd9869af5f7` |
| `out/boot-novalinux.prev.img` (bản 3.10) | 44.863.488 B | `7ac74a6291989b84ed71fc2005ba0f9c742a0e02e66ade495a4293ab741ecf52` |

## 4. Khoảng trống so với yêu cầu

| Yêu cầu master plan | Hiện trạng |
|---|---|
| `./nova build kernel/firmware/rootfs/framework/ui/recovery/image/ota` | MISSING — chỉ có script bash rời |
| `./nova test unit/integration/hardware` | PARTIAL — có `tools/camera/test_avi.c`, `tools/qeaf/test-host.sh`, các test host clipboard/music; chưa có runner chung |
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


## GPU runtime (2026-12-22)

- `build/build_native_initramfs.sh` nhận `NATIVE_GPU=1`: đóng runtime
  Turnip KGSL + Vulkan loader 1.4.363 + Mesa Zink/EGL/GLES2 + libdrm + ICD
  JSON + test binaries từ `GPU_STAGE` (mặc định `/root/build/gpu-stage`,
  stage bằng `tools/gpu/stage_gpu_runtime.sh`) và dynamic musl.
- Build GPU test: `bash tools/gpu/build_vqg_gles.sh`.
- Ảnh GPU dựng 2026-12-22: `out/native/initramfs-nova-native-gpu.cpio.lzma`
  sha `2b6b9430...`, `out/boot-nova-native-gpu.img` sha `30096bb0...`
  (46.518.272 B, `boot_verify=OK`, chưa flash).
- Chi tiết: `docs/GPU_ACCELERATION_AARCH64.md`.
