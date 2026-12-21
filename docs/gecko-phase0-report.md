# Báo cáo Phase 0 — Khảo sát tính khả thi trình duyệt Gecko/Firefox (NovaBrowser)

> Ngày đo: 2026-12-19 (giờ thiết bị UTC; log `run.log` in ICT = UTC+7).
> Phạm vi: **chỉ Phase 0** của `docs/GECKO_BROWSER_ROADMAP.md` (§3) theo 5 quyết
> định đã chốt trong `docs/gecko-decisions.md` (L1 package-fork, backend A Xorg,
> Firefox ESR mới nhất, UI stock + policies, codec mở + OSK `uinput`).
> Không build Firefox từ nguồn, không sửa `tools/browser-rs`, `tools/browser`,
> `tools/shell*`, `build/make_rootfs.sh`, không flash, không commit/push.
>
> **Kết luận nhanh:** Gecko (Firefox ESR 153.8.0-r0 Alpine aarch64) **chạy được
> thật trên máy violet** qua display bridge X11 (Xorg modesetting đã vá) +
> tinh chỉnh profiler; render trang HTTPS tiếng Việt có dấu + ảnh, cuộn bằng
> chạm và bánh xe, gõ URL vào omnibox bằng bàn phím ảo `uinput` rồi điều hướng
> thành công. Khởi động/mở `example.com` **đạt** ngân sách sau tinh chỉnh;
> tổng RSS **vượt** ngân sách đề xuất (chi tiết §7). Backend đã dùng là
> **A′ — Xorg modesetting (DRM/KMS) + vá driver**, không phải `xf86-video-fbdev`
> (fbdev thất bại trên kernel này, §4.1).

---

## 1. Môi trường đo

| Thành phần | Giá trị (đo trên máy) |
|---|---|
| Thiết bị | REDMI Note 7 Pro (`violet`), Snapdragon 675, 8 nhân, RAM 5.672.824 kB (~5,4 GiB), không swap |
| Kernel | `4.14.357-openela-perf-ge03e5ba22586-dirty`, cmdline `root=PARTUUID=c1f0ccaf-… want_initramfs rootwait ro init=/init` |
| Rootfs | Alpine 3.25 (initramfs RAM), `apk-tools 3.0.11-r0`, `/sbin/apk` có sẵn |
| `/opt` | ext4 bền `mmcblk0p87` 106,5 G, đã dùng 5,7 G, còn 95,3 G |
| `/opt/geckoroot` | **1,3 GB**, 254 gói apk, chroot độc lập với `/opt/chromeroot` |
| `/opt/apkcache` | 388,6 MB, 252 file `.apk` + `APKINDEX.*` + `APKBUILD.firefox*` + `mozconfig.firefox-esr` + `xs/` `xs-b/` (nguồn & build xorg) |
| Giờ máy | NTP đồng bộ sau khi Wi-Fi lên (đo lúc `Sat Dec 19 03:0x UTC 2026`); không gặp lỗi chứng chỉ |
| Tiến trình nền khác | `llama-server` (Nova AI) ~2,9 GB RSS chiếm 51% RAM, `nova-shell` ~94 MB |

### 1.1. Gói chính trong `/opt/geckoroot` (phiên bản + sha256 file apk)

| Gói | Phiên bản | sha256 (file apk trong `/opt/apkcache`) |
|---|---|---|
| **firefox-esr** | **153.8.0-r0** | `b3d5e6025a81334c8b2fce063b8034389af368933ae1ba5dab37df763eb3a269` |
| xorg-server | 21.1.26-r0 | `2748aa945c1a1cd0315b97176e5510d8013826c768a999b2e04d012cecb17dd6` |
| xorg-server-common | 21.1.26-r0 | `88dce0b84d89b797d5b17d8e0d39a266b640a70b85bdcc7d45e2412d36df8d2d` |
| xorg-server-dev | 21.1.26-r0 | `586228c90aa675ceaa35c3386f8e15a619c4c4b362dc51e7efb833d6b719dd0f` |
| xf86-video-fbdev | 0.5.0-r6 | (cài nhưng không dùng được — §4.1) |
| xf86-input-evdev / libinput | 2.11.0-r0 / 1.5.0-r0 | |
| gtk+3.0 | 3.24.52-r0 | |
| fontconfig / freetype / harfbuzz | 2.18.4-r0 / 2.14.3-r0 / 15.1.0-r0 | |
| font-noto (+common/math/symbols) | 2026.12.01-r0 | font OFL, phủ tiếng Việt (Noto Sans/Serif/Mono) |
| font-dejavu | 2.37-r6 | font OFL |
| clang23 / meson / ninja | 23.1.6-r0 / 1.12.1-r0 | dùng build modesetting_drv.so |
| gdb / weston / bubblewrap | 16.3-r4 / 16.0.0-r0 / 0.13.1-r1 | |
| xdotool / xwd / xrandr | 4.20260303.1-r0 / 1.0.9-r2 | |

Nguồn tải lại + cách dựng lại: `tools/display-bridge/source.lock`,
`tools/display-bridge/fetch-geckoroot.sh` (CDN Alpine v3.25 main+community
aarch64, giữ nguyên tên file cache có hậu tố hash của `apk`).

Cờ kernel liên quan (đọc `/proc/config.gz`): `CONFIG_INPUT_UINPUT=y`,
`CONFIG_SECCOMP=y`, `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_DRM_MSM=y`,
`CONFIG_USB_CONFIGFS_F_FS=y`; `/proc/sys/user/max_user_namespaces = 20951`
(nhưng bubblewrap/Glycin vẫn báo không sandbox được — §5).

---

## 2. Kiến trúc đã chứng minh (chạy thật, không phải giả lập)

```
nova-shell (giữ DRM master, vẽ UI)
  │  /opt/state/debug/cmd: "screen apps" → "tap 921 1618"  (tile NovaBrowser)
  ▼
/opt/apps/novabrowser/run.sh  →  /opt/state/novabrowser-gecko/harness.sh
  ├─ setup_dev: tmpfs /opt/geckoroot/dev + bind CHỌN LỌC node (KHÔNG /dev/video*)
  ├─ chroot /opt/geckoroot /usr/libexec/Xorg :0 -config …/xorg.conf   (modesetting_drv.so đã vá)
  ├─ fix_layout: xrandr DSI-1 1080x2340 primary + Virtual-1 off + --fb 1080x2340
  ├─ chroot … firefox-esr --no-remote --profile …/profile --kiosk|--width 1080 --height 2340 URL
  ├─ nb_helper daemon osk.fifo  → uinput: bàn phím "NovaBrowser OSK", con lăn "NovaBrowser Wheel"
  ├─ vtouch                     → uinput: màn hình chạm ảo "NovaVirtualTouch" → Xorg evdev "utouch"
  ├─ watcher: xdotool search/getwindowname/getwindowgeometry; log WIN/FIT (windowsize 1080x2340)
  └─ cleanup: quit FIFO trước, SIGTERM Firefox (chờ ≤8 s) rồi mới kill
```

* Mã nguồn bridge nằm ở `tools/display-bridge/` (chưa commit):
  `xorg/harness.sh`, `xorg/launch_via_shell.sh`, `xorg/watcher.sh`,
  `xorg/drm_probe.py`, `xorg/patches/0001-modesetting-ignore-non-range-enum-props.patch`,
  `input/nb_helper.rs`, `test/type-test.html`, `source.lock`, `fetch-geckoroot.sh`.
* Bản trên máy: `/opt/state/novabrowser-gecko/{harness.sh, launch_via_shell.sh, vtouch, type-test.html, profile/, url, mode, variant, osk.fifo, run.log, xorg-live.log}`;
  `/opt/geckoroot/usr/local/bin/nb_helper` (430.384 B, dựng bằng
  `rustc --target aarch64-unknown-linux-musl -C linker=rust-lld -C link-self-contained=yes -C strip=symbols -O tools/display-bridge/input/nb_helper.rs`).

### 2.1. Cách chạy lại

```sh
# Cấu hình (trên thiết bị):
B=/opt/state/novabrowser-gecko
echo https://example.com > $B/url      # URL mở
echo kiosk > $B/mode                   # kiosk | window (window = UI stock có thanh địa chỉ)
echo xorg-shadow > $B/variant          # biến thể display bridge
rm -f $B/run.stop $B/run.lock

# Mở đúng luồng handoff của shell (shell đang giữ card0):
sh $B/launch_via_shell.sh 921 1618     # tile NovaBrowser: cột 2 hàng 4 của lưới 4x6

# Trong lúc chạy — bàn phím ảo qua uinput:
printf 'type Nova 123\n' > $B/osk.fifo
printf 'key ctrl+l\n' > $B/osk.fifo ; printf 'type example.com\n' > $B/osk.fifo ; printf 'key enter\n' > $B/osk.fifo
printf 'wheel -15\n' > $B/osk.fifo      # con lăn (âm = cuộn xuống)
# Chạm ảo:
printf 'swipe 540 1800 540 700 500\n' > /tmp/vtouch
# Chụp màn hình:
chroot /opt/geckoroot /usr/bin/env DISPLAY=:0 xwd -root -silent -out $B/shot.xwd
# Dừng mềm (bắt buộc — không kill -9 Firefox khi nó còn treo):
touch $B/run.stop
```

Biến tổ hợp trong `nb_helper`: `key ctrl+l`, `key shift+…`, `key enter|backspace|tab|esc|up|down|left|right|home|end|pageup|pagedown|delete|f5|f6`.
Tọa độ chạm `vtouch`: pixel logic panel 0..1079 × 0..2339 (trùng hệ toạ độ root X 1080×2340).

---

## 3. Bằng chứng hiển thị & input

Ảnh PNG (chuyển từ `xwd -root` 1080×2340, đọc đúng kênh BGRX bằng PIL) lưu ở
`docs/gecko-phase0/`; file `.xwd` gốc 10.111.979 B mỗi ảnh nằm ở `tmp/` (không
commit). Tất cả đều là cửa sổ **1080×2340** thật trên DRM.

| # | Ảnh (`docs/gecko-phase0/`) | Nội dung chứng minh |
|---|---|---|
| 01 | `01-example-com-1080x2340.png` | `https://example.com` full màn (kiosk, đã FIT), 402 màu |
| 02 | `02-osk-typed-vao-input.png` | `type-test.html` cục bộ, OSK `type Nova 123` → tiêu đề cửa sổ `T[Nova 123] — Mozilla Firefox` (1.716 màu) |
| 03 | `03-omnibox-ctrl-l-go-url.png` | `key ctrl+l` mở omnibox + `type example.com` (khối xanh thanh địa chỉ; so với 02: khác 70.680 px trong bbox (0,31)-(1080,359)) |
| 04 | `04-dieu-huong-example-com.png` | sau `key enter`: tiêu đề `Example Domain — Mozilla Firefox` (điều hướng bằng bàn phím ảo uinput thành công) |
| 05 | `05-vi-wikipedia-tieng-viet.png` | `https://vi.wikipedia.org/wiki/Việt_Nam` — tiêu đề `Việt Nam – Wikipedia tiếng Việt — Mozilla Firefox`, 4.986 màu, chữ có dấu + ảnh/bbox |
| 06 | `06-vnexpress-tieng-viet.png` | `https://vnexpress.net` — tiêu đề `Báo VnExpress - Báo tiếng Việt nhiều người xem nhất — Mozilla Firefox`, 250.529 màu (ảnh báo chí) |
| 07 | `07-vnexpress-sau-cham-cuon.png` | sau `swipe` chạm ảo trên vnexpress (nội dung đã cuộn, xem §3.1) |

sha256 ảnh: 01 `78a5741c…`, 02 `2e6dbf02…`, 03 `261cf8cb…`, 04 `f8fa10da…`,
05 `7e0b4b17…`, 06 `054b19de…`, 07 `0b003d1c…`.

### 3.1. Cuộn trang (so pixel vùng 1080×2340 trước/sau, ngưỡng sai khác kênh > 8)

Thực hiện trên vnexpress (trang dài, ảnh nhiều), cửa sổ kiosk 1080×2340:

| Thao tác | Bbox thay đổi | Số pixel đổi (>8) | Tỉ lệ / 2.527.200 |
|---|---|---|---|
| `wheel -15` (lần 1, con trỏ (540,1300)) | (0,104)-(1080,2340) | **1.291.988** | 51,1 % |
| `wheel -15` (lần 2) | (0,114)-(1080,2340) | **1.382.357** | 54,7 % |
| `vtouch swipe 540 1800 → 540 700` (500 ms) | (0,114)-(1080,2340) | **1.215.922** | 48,1 % |

Dải trên y < 104/114 không đổi (thanh tiêu đề trang / vùng cố định), toàn bộ
phần nội dung bên dưới đổi → cuộn thật. Lưu ý trung thực: lần `swipe` đầu tiên
trên vi.wikipedia (gửi ~7 s sau khi tiêu đề trang hiện, trang còn đang tải ảnh)
chỉ đổi 16.295 px trong bbox (32,89)-(1052,265) — **không đủ chứng minh cuộn**;
sau khi trang ổn định (vnexpress) thì cả bánh xe và chạm đều cuộn rõ rệt như bảng.

### 3.2. Đường gõ chữ (uinput → evdev → Xorg → Firefox)

* `nb_helper daemon osk.fifo` tạo 2 thiết bị uinput: `NovaBrowser OSK`
  (`/dev/input/event6`) và `NovaBrowser Wheel` (`/dev/input/event7`); Xorg nhận
  `oskbd` (CoreKeyboard) + `osmouse` (SendCoreEvents).
* `type-test.html` (trang cục bộ, `<input id="q" autofocus>`) đặt
  `document.title = 'T[' + value + ']'` để kiểm chứng không cần OCR:
  `type Nova 123` → `xdotool getwindowname` = `T[Nova 123] — Mozilla Firefox`.
* `key ctrl+l` + `type example.com` + `key enter` → tiêu đề đổi sang
  `Example Domain — Mozilla Firefox`. Lưu ý: ở chế độ `--kiosk` thì `ctrl+l`
  **không** mở omnibox (trang trắng/trang lỗi); phải dùng `mode=window`
  (`--width 1080 --height 2340`, UI stock có thanh địa chỉ).
* `/dev/uinput` có thật trong chroot nhờ `setup_dev()` bind node này; XTest
  (`xdotool`) có sẵn làm dự phòng nhưng chưa cần dùng (`xdotool` chỉ dùng cho
  cửa sổ/FIT, không gõ phím).

---

## 4. Display bridge: thử A → A′ (Xorg modesetting vá) → B (weston)

### 4.1. A (Xorg + `xf86-video-fbdev` trên `/dev/fb0`) — THẤT BẠI

Xorg fbdev dừng với `(EE) no screens found` trên kernel MSM 4.14 này (không có
fbdev KMS giả lập khớp cho fb0). Giữ log làm bằng chứng lỗi nguyên văn.

### 4.2. A′ (Xorg modesetting trên DRM/KMS) — CHẠY ĐƯỢC sau khi vá modesetting

* `modesetting_drv.so` gốc (xorg-server 21.1.26) **segfault khi khởi tạo**:
  connector DSI-1 có property MSM `topology_control` cờ `DRM_MODE_PROP_BITMASK`
  (không phải RANGE/ENUM) → `drmmode_create_props` không tạo atom (NULL) nhưng
  vẫn đưa vào danh sách, `drmmode_output_set_property` đọc `p->atoms[j+1]` →
  crash (xác nhận bằng gdb 16.3 trong geckoroot).
* Patch 3 chỗ: `tools/display-bridge/xorg/patches/0001-modesetting-ignore-non-range-enum-props.patch`
  (bỏ qua prop không phải RANGE/ENUM, chặn `count_enums <= 0`, guard
  `j < count_enums`, bỏ qua `p->atoms == NULL`). Build bằng clang23 + meson/ninja
  ngay trong `/opt/apkcache/xs-b`, thay `usr/lib/xorg/modules/drivers/modesetting_drv.so`
  (500.704 B, giữ `.orig`). sha256 patch `683c6cc4…`.
* **Sự cố bố cục màn hình:** MSM 4.14 khai báo 2 output connected: `DSI-1`
  1080×2340 (primary) và `Virtual-1` 1792×1344 → root mặc định 1792×2340.
  `fix_layout()` trong harness chạy vòng `xrandr --output DSI-1 --mode 1080x2340x60x183257 --pos 0x0 --primary`,
  `--output Virtual-1 --off`, `--fb 1080x2340` → `Screen 0: minimum 320 x 200, current 1080 x 2340, maximum 8640 x 8640`.
  Log Xorg có `(EE) modeset(0): failed to set mode: Invalid argument` (vô hại,
  fb vẫn cấp 1080×2340 và render đúng).
* **Không có WM:** `--kiosk` (EWMH fullscreen) không tự phủ màn (cửa sổ ra
  972×1040). Harness thêm `watcher`: khi tên cửa sổ khớp `*Mozilla Firefox`
  → `xdotool windowsize <id> 1080 2340` + `windowmove 0 0`, log
  `FIT id=… -> 1080x2340+0+0 (khong co WM: kiosk EWMH fullscreen khong tu phu)`.
  `xdotool getwindowfocus` lỗi `XGetInputFocus returned the focused window of 1 … BadWindow`
  (không WM đặt focus) → không dùng; `search --class firefox-esr`,
  `getwindowname`, `getwindowgeometry`, `windowsize`, `windowmove` đều chạy.

### 4.3. B (wayland/weston) — THẤT BẠI (đã thử, giữ log)

`weston --backend=drm-backend.so` (libweston 16.0.0, pixman) dừng ở
`Assertion failed: !weston_drm_format_array_find_format` (DRM backend không
nhận format dumb buffer phù hợp trên kernel 4.14/MSM); `LIBSEAT_BACKEND=noop`
được đặt để tránh thiếu logind. Không dựng compositor `wl_shm` riêng trong
Phase 0 (quyết định Q2: đánh giá lại B ở Phase 1; A′ đã đủ chạy).

### 4.4. Tổ hợp render phần mềm đang dùng

Env khi chạy Firefox trong chroot: `HOME=/opt/state/novabrowser-gecko`,
`MOZ_X11_EGL=0`, `LIBGL_ALWAYS_SOFTWARE=1`, `GDK_BACKEND=x11`,
`NO_AT_BRIDGE=1`, `DBUS_SESSION_BUS_ADDRESS=disabled:`.
Prefs (`profile/user.js`, 2.416 B): `gfx.webrender.software=true`,
`layers.acceleration.disabled=true`, `webgl.disabled=true`,
`gfx.canvas.accelerated=false`, `dom.ipc.processCount=1`,
`browser.tabs.remote.autostart=true`, `fission.autostart=false`,
`browser.tabs.remote.separatePrivilegedContentProcess=false`,
`browser.tabs.remote.separatePrivilegedAboutContentProcess=false`,
`accessibility.force_disabled=1`, `remote.active-protocols=0`,
telemetry/Pocket/updater/safebrowsing-download tắt, `browser.startup.page=0`,
`browser.aboutwelcome.enabled=false`, welcome URL rỗng,
**tinh chỉnh sau đo lần đầu:** `extensions.webextensions.remote=false`,
`media.rdd-process.enabled=false`, `network.process.enabled=false`,
`media.ffmpeg.enabled=false`, `media.hardware-video-decoding.enabled=false`,
`browser.cache.memory.capacity=32768`, `browser.sessionstore.resume_from_crash=false`.
Không đặt `MOZ_DISABLE_CONTENT_SANDBOX=1`; Firefox chỉ tự in cảnh báo
`WARNING: Glycin running without sandbox. Bubblewrap (bwrap) doesn't work in the environment.`
và `Failed to create DBus proxy for org.a11y.Bus …` (vô hại).

---

## 5. Lỗi gặp phải & cách xử lý (log nguyên văn ở nơi có)

| Triệu chứng | Nguyên nhân gốc (bằng chứng) | Cách xử lý |
|---|---|---|
| Firefox khởi động **~145 s** mới ra cửa sổ | Thread chính kẹt `open()` trên `/dev/video*`: `wchan=_request_firmware`, `/proc/<pid>/stack`: `v4l2_open → msm_v4l2_open → msm_vidc_open → msm_comm_try_state → venus_hfi_core_init → subsystem_get_with_fwname → __subsystem_get → subsys_powerup → pil_boot → request_firmware → _request_firmware` (Venus không có firmware); log `Sandbox: Couldn't query capabilities of video device /dev/video0|1` | `setup_dev()` dựng tmpfs `/dev` trong chroot, bind **chỉ** `null zero full random urandom tty console ptmx uinput`, `/dev/pts`, `/dev/shm`, `/dev/dri`, `/dev/input`, `/dev/snd`, `/dev/net/tun`, symlink `fd/stdin/stdout/stderr`; log `DEV restricted: … video_nodes=0`. Khởi động còn ~4–5 s |
| Máy reboot khi `kill` tiến trình đang kẹt V4L2 / lúc chạy thử | Quan sát: vài lần reboot trong phiên (uptime 0, `/tmp` mất, shell đổi pid); `/proc/last_kmsg` không có, `/sys/fs/pstore/` rỗng. Lưu ý: **có agent khác cùng làm việc trên máy/repo trong lúc này** (nhánh boot-screen đang build/flash boot+recovery và reboot máy — thấy trong `CHANGELOG/2026-12-19.md`), nên không quy hết cho Firefox | Tránh `/dev/video*` (không còn kẹt), luôn `SIGTERM` Firefox + chờ trước khi `kill -9`; chấp nhận `/tmp` mất sau reboot (state bền nằm ở `/opt`) |
| Harness treo, kênh debug shell không phản hồi | `cleanup()` ghi `quit` vào FIFO **sau khi** đã kill `nb_helper` → `open(O_WRONLY)` trên FIFO không có reader block vô hạn → shell kẹt `wait` | Gửi `printf 'quit\n' > osk.fifo` ở **đầu** `cleanup()` (khi `nb_helper` còn đọc), SIGTERM Firefox chờ ≤8 s (lưu startupCache), rồi mới kill |
| Sau reboot Wi-Fi không lên (1 lần) | `/tmp/wifi-up.log`: `wlfw port: none` (dịch vụ WLFW QRTR svc=69 không quảng bá), `echo ON rc=1`, không có `wlan0`; chạy lại `wifi-up.sh` vẫn `wlfw port none` | Reboot lại (do agent khác/công việc chung) → boot kế tiếp `wifi-up` xong 84 s, `wlan0` + `default via 192.168.0.1` + DNS `192.168.0.1`; ghi nhận đây là flake theo từng lần boot của modem/WLFW |
| Kết nối SSH đứt `10054` ngay lúc gửi lệnh tap mở app | Xảy ra lúc shell nhả DRM / Xorg đổi mode; lệnh phía máy **vẫn chạy tiếp** (kiểm `run.log`) | Bỏ qua và kiểm `run.log`/`run.lock` thay vì gửi lại lệnh |
| `Failed creating new xdo instance` | Xorg đã chết (máy reboot giữa lúc đó) | Chạy lại sau khi máy ổn định |
| `MediaDecoder … Decode error: NS_ERROR_DOM_MEDIA_FATAL_ERR` + `process 4707 exited on signal 11` trên vnexpress | Trang tin có video; prefs tắt `media.ffmpeg.enabled` (đúng Q5: không ffmpeg hệ thống) → video không giải mã được, 1 tiến trình phụ thoát; trang vẫn render bình thường | Chấp nhận (codec mở builtin còn lại; H.264/AAC không thêm) |
| `failed to set mode: Invalid argument` trong Xorg log | Lỗi khi `xrandr` đổi mode DSI-1 (MSM 4.14) nhưng fb 1080×2340 vẫn cấp & hiển thị đúng | Bỏ qua (log noise) |
| `prefs.js` giữ prefs proxy thử nghiệm sau khi bỏ khỏi `user.js` | Firefox ghi prefs user đã set xuống `prefs.js` | Xoá dòng `network.proxy.*` trong `prefs.js` (bài học: cẩn thận prefs một lần, dùng `user.js` cho giá trị cuối) |

---

## 6. Khảo sát build source (L2) — KHÔNG build

* **Nguồn:** APKBUILD `community/firefox-esr` (`pkgver=153.8.0`, `pkgrel=0`,
  `_releasedate=2026-11-24`, 354 dòng, `_llvmver=23`, phụ thuộc
  `ffmpeg7-libavcodec`, makedepends `clang23`, `cargo`, `cbindgen`, `nodejs`,
  `nasm`, `python3`, …). Tarball nguồn Mozilla:
  `https://archive.mozilla.org/pub/firefox/releases/153.8.0esr/source/firefox-153.8.0esr.source.tar.xz`
  (**768 MiB**, 23-Nov-2026). Đã lưu `APKBUILD.firefox-esr`, `APKBUILD.firefox`,
  `mozconfig.firefox-esr` vào `/opt/apkcache` (không commit vào repo).
* **mozconfig của aports:** `--enable-default-toolkit=cairo-gtk3-wayland`,
  `--enable-linker=lld`, `--enable-ffmpeg`, `--enable-pulseaudio`,
  `--enable-system-pixman/ffi/icu/jpeg/libvpx/nspr/nss/png/webp/zlib`,
  `--disable-updater`, `--disable-tests`, `--enable-official-branding`,
  `--enable-optimize="$CFLAGS"`, `--enable-packed-relative-relocs`… Lưu ý:
  toolkit mặc định là `cairo-gtk3-wayland`; khi build NovaBrowser (L2) giữ
  X11 bằng `GDK_BACKEND=x11` (như Phase 0) hoặc đổi sang `cairo-gtk3` nếu cần.
* **Tài nguyên host đo lúc khảo sát:** Intel i7-8750H (6 nhân/12 luồng),
  RAM 15,8 GB (còn trống 3,42 GB), `D:` còn **5,2 GB**, `C:` còn 244,9 GB;
  có `node v22.23.4`, `nasm 3.01`, `yasm 1.3.0`, `python 3.13.14`,
  `rustc/cargo 1.100.1`, `gcc` (MinGW 16.2.0); **không có** `clang`/`lld`/`zig`
  trong PATH Git Bash; không dùng được `wsl.exe` trong phiên này (chặn sandbox).
* **Tài nguyên trên máy:** `/opt` còn 95,3 GB trống; `clang23 23.1.6`, `meson`,
  `ninja`, `gdb` đã có trong `/opt/geckoroot`; chưa có `cargo/rustc aarch64`,
  `nodejs`, `nasm` trong geckoroot. `rustc` trên Windows đã cross-compile được
  aarch64-musl bằng `rust-lld` (đã dùng cho `nb_helper` và `vtouch`).
* **Ước tính L2:** nguồn 768 MiB → giải nén ~3–4 GB, build + object +
  Rust/LLVM ~15–25 GB đĩa, 4–10 giờ trên 8 nhân (nhanh hơn trên máy để bàn,
  nhưng `D:` chỉ còn 5,2 GB; `C:` đủ chỗ nhưng cần Linux/container). Link
  `libxul` cần ~6–8 GB RAM → trên máy 6 GB (đang có `llama-server` 2,9 GB) dễ
  OOM, phải dừng `nova-server` hoặc link bằng lld có giới hạn/`swap` trên `/opt`.
  Đường khả thi Phase 1: (1) container/VM Alpine aarch64 trên PC (cần ~25 GB
  đĩa Linux — huy động từ `C:` bằng WSL2 nếu bật được, hoặc ổ USB/partition);
  hoặc (2) build ngay trong `/opt/geckoroot` trên máy (cài `cargo`, `nodejs`,
  `nasm`, `lld` qua apk, dùng `/opt` 95 GB trống) chấp nhận 4–8 h và phải tắt
  `llama-server`. Chưa thử `./mach configure` trong Phase 0.
* **Chốt (xem `docs/gecko-decisions.md` mục Phase 0):** giữ **L1** làm baseline
  chạy được của Phase 0; **mục tiêu L2 ở Phase 1** nếu chuẩn bị đủ đĩa/RAM
  theo một trong hai đường trên, ngược lại tiếp tục L1 có kiểm soát + ADR.

---

## 7. Bảng đo hiệu năng & Exit Gate

Cách đo: epoch từ `run.log` (`XORG_OK`, `FIREFOX_START`, dòng `WIN … name="…"`
đầu tiên có tiêu đề trang/`Mozilla Firefox`); RSS = `VmRSS` từng tiến trình,
PSS = `Pss:` trong `smaps_rollup` (script `tmp/measure.sh`, chạy trên máy, ghi
tại thời điểm sau khi trang hiện 26–110 s); CPU = hiệu `utime+stime` của
`/proc/<pid>/stat` (HZ=100) trong cửa sổ 5 s. Máy 8 nhân; 100 tick/5 s = 1 lõi
= 12,5 % tổng CPU.

### 7.1. Trước tinh chỉnh (để so sánh)

| Run (2026-12-19 UTC) | Cửa sổ / trang | FIREFOX_START → tiêu đề | Tổng RSS (Firefox+Xorg) | Tổng PSS |
|---|---|---|---|---|
| 01:10–01:11, DRM Xorg, example.com | `Example Domain` | 1797642626 → 1797642641 = **15 s** | 803,9 MB (Firefox 722,8 MB + Xorg 81,0) | 528,1 MB (475,3 + 52,8) |
| 01:20, DRM Xorg, window, type-test | `T[]` | 1797643283 → 1797643299 = **16 s** | — | — |

(thời gian 15–16 s một phần do profile mới/khởi động lần đầu và các tiến trình phụ WebExtensions/Privileged About; xem tinh chỉnh ở §4.4.)

### 7.2. Sau tinh chỉnh (prefs §4.4 + `setup_dev` hạn chế)

| Run (UTC) | Trang / chế độ | Cửa sổ hiện | Tiêu đề trang (nội dung) | Tổng RSS (7 tiến trình gồm Xorg) | Tổng PSS | CPU 5 s |
|---|---|---|---|---|---|---|
| 02:59, #1 | `https://example.com`, kiosk | +1–2 s (`FIREFOX_START` 1797649172 → cửa sổ 1797649173/174) | **+5 s** (1797649177) | **778.496 kB** (760,3 MiB); Firefox 697,4 MB + Xorg 81,1 MB | 502.566 kB (490,8 MiB) | 14 tick = 0,14 s = **2,8 % 1 lõi** (Xorg 14, Firefox 0) |
| 03:03, #2 | `https://vi.wikipedia.org/wiki/Việt_Nam`, kiosk | +1 s (XORG_OK/FIREFOX_START 1797649399 → 1797649400) | **+5 s** (1797649404) | **953.732 kB** (931,4 MiB) | 660.594 kB | 611–633 tick/5 s ≈ **1,2 lõi** (12–15 % tổng CPU) — trang bài viết nhiều ảnh, đo lúc +10 s và +110 s sau launch vẫn ~1,2 lõi |
| 02:50, #3 (trang nặng) | `https://vnexpress.net`, kiosk | — (`LAUNCHED` 1797648618) | +12 s (1797648630), trang còn tải/CPU cao sau 90 s | **1.357.564–1.417.264 kB** (1,30–1,35 GiB) | 999.843–1.058.971 kB | 970–988 tick/5 s ≈ **1,9–2,0 lõi**; 1 tiến trình phụ signal 11, MediaDecoder lỗi video (ffmpeg tắt) |
| 02:42, trực tiếp SSH | vi.wikipedia, kiosk | — | XORG_OK/FIREFOX_START 1797648131 → 1797648135 = **+4 s** | — | — | — |

Chi tiết tiến trình (example.com #1): Xorg 81,1 MB RSS / 53,4 PSS; `firefox-esr`
404,7 / 317,3; crashhelper 0,2 / 1,5; forkserver 49,7 / 18,5; Web Content
90,6 / 35,9; Utility Process 29,2 / 8,9; Privileged Content 123,0 / 67,1 (MB).
So với trước tinh chỉnh, tiến trình WebExtensions (~102 MB) đã biến mất; vẫn
còn Utility Process và Privileged Content (about) do `dom.ipc.processCount=1`
không gộp các tiến trình đặc quyền.

### 7.3. Exit Gate 1–7

| Gate | Nội dung | Kết quả | Ghi chú |
|---|---|---|---|
| **1** | Hiển thị fullscreen 1080×2340 qua bridge; ảnh `example.com` + trang tiếng Việt có dấu + ảnh | **ĐẠT** (với A′ modesetting vá, không phải fbdev) | Ảnh 01, 05, 06; tiêu đề tiếng Việt đúng; không font pixel (Noto/DejaVu OFL) |
| **2** | Cuộn bằng chạm; gõ URL omnibox bằng bàn phím ảo → điều hướng | **ĐẠT** | Chạm `vtouch` + bánh xe `nb_helper`: vùng nội dung đổi 1,22–1,38 M px (§3.1). OSK `uinput` gõ vào input (02) + omnibox (03) + Enter → `Example Domain` (04). Chỉ chạy omnibox ở `mode=window`; kiosk không có thanh địa chỉ |
| **3** | HTTPS xác thực đúng, giờ NTP, không bỏ qua chứng chỉ | **ĐẠT** | NTP đồng bộ khi Wi-Fi lên; 3 site HTTPS thật (example.com, vi.wikipedia.org, vnexpress.net) hiển thị nội dung, không cấu hình ngoại lệ chứng chỉ |
| **4** | Bảng số đo ≥2 lần + phiên bản + sha256 | **ĐẠT một phần — RSS vượt ngân sách** | Khởi động: cửa sổ 1–2 s (≤8 s ✓); `example.com` 5 s (≤6 s ✓); vi.wikipedia 5 s; vnexpress nặng 12 s (✗). **RSS: 760 MB (example) / 931 MiB (wiki) / 1,30 GiB (vnexpress) theo tổng RSS → vượt 600 MB**; theo tổng PSS example 491 MiB (đạt), wiki 645 MiB (vượt nhẹ). 6 tiến trình Firefox + Xorg dù đã set 1 content process; nền `llama-server` chiếm 2,9 GB/5,4 GiB. CPU rảnh example 2,8 % 1 lõi ✓; wiki/vnexpress ~1,2–2,0 lõi do trang nặng + render phần mềm |
| **5** | Khảo sát source + chốt decisions | **ĐẠT (khảo sát)** | §6; `docs/gecko-decisions.md` đã điền kết quả Phase 0; L1 chạy được, L2 chờ đủ nguồn lực Phase 1 |
| **6** | Không phá hiện trạng | **ĐẠT** | Không sửa `tools/browser-rs`, `tools/browser`, `tools/shell*`, `build/make_rootfs.sh` (các file `M` của `tools/shell*`/`build/*` trong `git status` là thay đổi có sẵn của agent khác, không phải phiên này); `/opt/chromeroot`, `/opt/apps/novabrowser` còn nguyên; sau khi dừng run shell pid 753 giữ `card0` trở lại, `state.txt` `screen=1 apps=20`; không flash, không commit |
| **7** | Tài liệu + CHANGELOG + daily + memory | **ĐẠT** | Báo cáo này, `gecko-decisions.md`, `CHANGELOG.md`, `CHANGELOG/2026-12-19.md`, `docs/README.md`, hai bản memory `2026-12-19.md` |

### 7.4. Nguyên nhân vượt RSS & tinh chỉnh đã thử / chưa thử

* Đã thử: `dom.ipc.processCount=1`, tắt fission/privileged-about process, tắt
  telemetry/Pocket/updater/safebrowsing, tắt RDD/network process/ffmpeg,
  `extensions.webextensions.remote=false`, `browser.cache.memory.capacity=32768`.
* Vẫn còn (nguồn RSS): tiến trình parent `firefox-esr` 405–439 MB (bộ Gecko +
  WebRender SWGL + font/GTK + cache), Web Content 90–212 MB (tùy trang),
  Privileged Content ~123 MB, Utility ~29–45 MB, forkserver ~50 MB, Xorg ~81 MB.
  `crashhelper` không đáng kể. Với `browser.tabs.remote.autostart=false`
  (tắt e10s hoàn toàn) có thể giảm ~100–250 MB nhưng UI chậm/không chuẩn, chưa
  đo (đề xuất thử ở Phase 1). Ngân sách 600 MB với 1 content process khó đạt
  nếu giữ stock UI + Fission tắt một phần; cần quyết định lại ngân sách hoặc
  chấp nhận PSS ~500–650 MB trên máy 5,4 GiB khi không có `llama-server`.
* CPU trang tĩnh (example.com) rất thấp; trang có ảnh/đồ họa (wiki, vnexpress)
  tốn 1–2 lõi vì render hoàn toàn bằng phần mềm (SWGL + không GPU); đây là giới
  hạn phần cứng/kernel (kgsl không Mesa), không phải lỗi cấu hình.

---

## 8. Giới hạn hiện tại & việc còn lại cho Phase 1 (chưa làm)

1. **Không có WM/compositor:** FIT cửa sổ bằng `xdotool` sau khi cửa sổ map;
   Phase 1/2 nên có WM tối giản hoặc cửa sổ fullscreen thật để bỏ watcher/FIT,
   đồng thời hỗ trợ bàn phím ảo vẽ đè (hiện OSK chưa được vẽ lên X; đường gõ đã
   chứng minh bằng `uinput` qua FIFO).
2. **Backend B (Wayland/wl_shm):** weston thất bại trên kernel này; Phase 1
   đánh giá compositor `wl_shm` nhỏ (hoặc weston với cấu hình pixman khác)
   song song giữ A′.
3. **Sandbox:** bubblewrap/Glycin báo không sandbox được; seccomp bật ở kernel
   nhưng chưa thử content sandbox đầy đủ. Không dùng `MOZ_DISABLE_CONTENT_SANDBOX`.
4. **RSS/CPU:** xem §7.4; thử tắt e10s, giảm process phụ, hoặc lộ trình L2 bỏ
   bớt thành phần (telemetry/updater/WebExtensions/DevTools) để hạ RSS.
5. **Nguồn L2:** chuẩn bị `tools/gecko/source.lock` (ESR 153.8.0esr sha256),
   `mozconfig`, patch queue, branding NovaBrowser, policies/prefs; chọn đường
   build (container/VM aarch64 trên PC hay build trong `/opt/geckoroot` trên
   máy); ước tính 15–25 GB đĩa, 4–8 h; xuất bản L1 (bản Firefox ESR hiện tại)
   làm baseline so sánh không hồi quy >15 %.
6. **Vận hành máy:** trong lúc Phase 0 máy bị reboot vài lần (có phần do agent
   khác đang flash/reboot boot+recovery song song); mỗi lần reboot `/tmp` mất,
   `/opt` còn nguyên, Wi-Fi có 1 lần không lên (`wlfw port: none`) rồi boot sau
   lên lại; kênh debug shell cần đóng FIFO đúng thứ tự (§5). Không flash gì
   trong phiên này.
7. **File hot-swap chưa sạch trên máy (tuỳ chọn dọn):** `/opt/state/novabrowser-gecko/shot-*.xwd`, `probe*.xwd`, `core/core` (24 MB) — giữ `run.log`, `xorg-live.log`.

## 9. Đính chính & sửa lỗi sau Phase 0 — màn hình vật lý đen (2026-12-19 11:12 UTC+7)

- **Hiện tượng:** mở NovaBrowser từ tile Home trên máy → Xorg và Firefox chạy bình thường, log `FIT id=… 1080x2340+0+0`, ảnh `xwd` có nội dung Wikipedia, nhưng **màn hình DSI thật chỉ đen**. Các ảnh 01–07 ở §3 là framebuffer của X server (`xwd`), không phải scanout vật lý — bằng chứng cũ chưa đủ cho hiển thị thật.
- **Nguyên nhân gốc:** `xorg-live.log` có `(EE) modeset(0): failed to set mode: Invalid argument`; `dmesg`:
  `msm-dsi-display:[dsi_display_find_mode] … failed to find mode for v_active 2340 h_active 1080 fps 0 pclk 183257`
  và `[drm:sde_encoder_virt_atomic_check:1129] … failed to get mode info, rc = -22`.
  `drmmode_ConvertToKMode()` của modesetting (`drmmode_display.c`) không điền `kmode->vrefresh` (bằng 0 do `memset`). Kernel MSM 4.14 (sde/dsi) so khớp mode panel DSI theo `fps`, `drm_mode_convert_umode` chép nguyên `vrefresh` → `fps 0` không khớp bảng mode `sde_nt36672a` (60 fps) → `drmModeSetCrtc` trả `EINVAL`; Xorg vẫn vẽ vào shadow FB nên `xwd`/`xrandr` trông "đúng".
- **Sửa:** patch `tools/display-bridge/xorg/patches/0002-modesetting-fill-kmode-vrefresh.patch` (sha `6c0ca23e2128678253e6898bd1afb270e8f622da4baa1e40f23b11bf7a4fa422`) thêm tính `vrefresh = round(Clock*1000 / (HTotal*VTotal))` (60) vào `drmmode_ConvertToKMode`.
- **Rebuild:** trong chroot `/opt/geckoroot`: `mount --bind /opt/apkcache /opt/geckoroot/opt/apkcache` rồi `ninja -C /opt/apkcache/xs-b hw/xfree86/drivers/modesetting/modesetting_drv.so`, cài vào `/opt/geckoroot/usr/lib/xorg/modules/drivers/modesetting_drv.so` (sha mới `4160760285d159f2ea999b3819b9273ebceda29a14dc043edb0fed6279063809`; bản cũ giữ `.pre-vrefresh`, sha `1a2746fb…`).
- **Kiểm chứng lại (11:12 ICT):** khởi động NovaBrowser qua tile Home (`launch_via_shell.sh 921 1618`) → `xorg-live.log` **không còn** `(EE) … failed to set mode` (chỉ còn `Allocate new frame buffer 1080x2340 stride`); `dmesg` sau đó: `dsi-ctrl:[_dsi_ctrl_setup_isr] [DSI_0] IRQ 443 registered`, `thermal_sys: screen_state_for_thermal_callback: MSM_DRM_BLANK_UNBLANK` — panel DSI thật đã nhận mode và bật sáng; Firefox tới title Wikipedia (`WIN id=2097156 … 1080x2340`) và `FIT`. Các lỗi `msm_atomic_commit failed to dispatch commit to any CRTC` / `sink doesn't support HDR` còn xuất hiện lúc Xorg dò output (`Virtual-1`/`DP-1`, trước khi unblank) — không chặn đường scanout DSI.
- **Cập nhật:** thêm `0002` vào `tools/display-bridge/source.lock`; cập nhật `CHANGELOG.md`, `CHANGELOG/2026-12-19.md`, memory cùng ngày.

## 10. Chế độ điện thoại dùng thành phần OS (2026-12-19 17:07 UTC+7)

- **Yêu cầu:** NovaBrowser khởi động rất chậm và đang là bản cho PC; làm lại để chạy
  trên điện thoại responsive, **dùng bàn phím và các thành phần khác của OS, không tự
  design riêng**.
- **Nguyên tắc:** một bàn phím (một layout/Telex/geometry `tools/ui-kit/nova-kb.c`), một
  clipboard (`nova-clipboard.c`), một thanh trạng thái (`nova-status.c`), một dải Home
  (`nova-home-indicator.c`), một engine cử chỉ (`nova-gesture.c`), một engine cuộn
  (`nova-scroll.c`), một bộ theme/font (`nova-ui.h` + Roboto/MaterialIcons của OS).
  Không còn `matchbox-keyboard`, `keyboard.xml`, `nova-gesture` tự viết hay bàn phím vẽ
  riêng trong app. Đã xoá khỏi repo các file thiết kế cũ (`phone/keyboard.xml`,
  `input/nova_gesture.c`, `input/nova_touch.c`, `xorg/watcher.sh` — thay bằng
  `xorg/launch_via_shell.sh`).
- **Kiến trúc mới (2 tiến trình trong chroot geckoroot):**
  - **`nova-phone`** (`tools/display-bridge/phone/nova_phone.c` + shim
    `nova_ui_x11.c`): một tiến trình X11, cửa sổ override-redirect (không WM), vẽ vào
    buffer 1080×2340 rồi blit 3 cửa sổ con: `nova-statusbar` 1080×72 tại (0,0),
    `nova-home-indicator` 1080×72 tại (0,2268), `nova-keyboard` 1080×792 tại (0,1476)
    chỉ map khi hiện. Vẽ bằng đúng `nova-status.c`, `nova-home-indicator.c`
    (`nv_hi_draw_xrgb`, pill alpha 205 / auto-contrast), `nova-kb.c`
    (`kb_layout/kb_draw/kb_draw_toolbar/kb_clip_*` + Telex + trang `123` + 7 icon
    toolbar), `nova-clipboard.c`, font OS `/usr/share/fonts/{Roboto,MaterialIcons}.ttf`
    qua `stb_truetype` (shim thay `nova-ui.c` vì môi trường X11 không có framebuffer
    VQE), theme `/opt/state/theme`, `font_scale`, `kb_vi` dùng chung với OS. Giữ input
    focus ở cửa sổ Firefox. Nghe `ClientMessage _MB_IM_INVOKER_COMMAND` trên root do
    module GTK `matchbox-im-invoker` của Firefox phát khi ô nhập focus/blur: op 1 →
    hiện bàn phím, op 2 → ẩn, op 3 → đảo; mỗi lần đổi thì ép lại hình học Firefox:
    không bàn phím `(0,72) 1080×2196`, có bàn phím `(0,72) 1080×1404` để trang reflow
    (tiêu đề test: `ih=971 vv=504x971 ow=504x1025` ↔ `ih=601 vv=504x601 ow=504x655`,
    `dpr=2.143 coarse=true hover=false touch=false ua=mobile`).
  - **Gõ chữ:** trạng thái text của bàn phím (buffer UTF-8 + Telex) được tiêm vào
    Firefox bằng XTest keycode: tìm tiền tố chung, gửi BackSpace cho ký tự lệch rồi gửi
    từng codepoint (ASCII/Latin-1 keysym, còn lại `0x01000000|cp`; ký tự hoa A–Z/À–Þ
    giữ Shift_L vì XKB map keysym chữ hoa về level chữ thường). Keycode mượn từ pool
    trống (`XChangeKeyboardMapping`, 102 slot trống trong 8..255) rồi `XSync`. Clipboard
    lấy từ `/opt/state/clipboard.d` dùng chung của OS (10 mục thật trên máy), chọn mục
    → `kb_clip_payload` → chèn vào buffer → tiêm. Nút mic gọi `nova-kb-voice.h`
    (`kb_voice_toggle`); thiếu helper trong chroot thì toast báo lỗi. Telex bật/tắt lưu
    `/opt/state/kb_vi` như OS.
  - **`nova-touch`** (`tools/display-bridge/phone/nova_touch.c`): EVIOCGRAB
    touchscreen (slot 0), dùng `nova-gesture.c` cho vùng hệ thống (edge 90, top 150,
    bottom 171, commit bottom 261 px, hold 350 ms, đọc `/opt/state/gesture.conf`) và
    `nova-scroll.c` cho nội dung (slop 24, friction 4200/1000, minv 400, stopv 40,
    bounce 0). Vuốt trang → `nv_scroll_*` → bánh xe XTest nấc 5/4 mỗi 150 px + quán
    tính 60 Hz tới khi rảnh (tối đa 1,6 s); chạm trang → click XTest; chạm vùng UI
    (bàn phím/thanh) → nhấn nhả chuột trái; cử chỉ OS: Home (vuốt lên), Recents
    (vuốt lên giữ ≥350 ms), Control Center (vuốt từ đỉnh), Back (cạnh trái/phải →
    Alt+Left), đổi app (vuốt ngang dải Home phải/trái → prev/next). Thoát app theo
    hợp đồng shell: ghi `/opt/state/after_app` (`home/recents/control/prev/next`) rồi
    `run.stop`; log `touch: gesture … -> exit app (…)`.
  - **`harness.sh` phone mode:** `WIN_H=2196 BAR_H=72 FF_W=504 FF_H=1025`; bỏ
    matchbox-keyboard/nova-gesture; chạy `nova-touch /dev/input/event1 touch.log
    run.stop` và `nova-phone run.stop gesture.log`; watcher không còn tự resize/move
    Firefox (nova-phone sở hữu hình học); cleanup/pre-kill đổi sang
    `nova-phone|nova-touch`. `deploy.sh` đẩy nguyên mã `tools/ui-kit/` + shim + nguồn
    phone lên `$BASE/os/`, chép font OS vào chroot, build bằng clang trong chroot.
- **Kiểm chứng trên máy (launch 1797674032, 1797674510, 1797674578, 1797674612;
  vtouch uinput thật + `nova-touch` trên `/dev/input/event6`, chạy trong chroot):**
  - Khởi động: `=== run` → `XORG_OK` +1 s → `FIREFOX_START` +1 s → cửa sổ Firefox
    +5–6 s → tiêu đề trang `ih=971 …` +5–7 s (các lần 1797674510→515, 578→585,
    612→619). Ảnh chụp trạng thái tĩnh trước đó: thanh trạng thái 0–71 nền `NV_BG`
    (15,19,23), đồng hồ bbox (51,20)-(135,50), icon phải tới x=1016; dải dưới
    2268–2339, pill Home màu (199,201,205) bbox ~(339,2301)-(740,2315); bàn phím
    1476–2267, viền `NV_PANEL2` hàng 1476–1477, toolbar ~1499–1584, 4 hàng phím
    1614–1763 / 1776–1925 / 1938–2087 / 2100–2249, phím Enter teal `NV_ACCENT`.
  - Focus ô nhập trên trang (tap 500,622) → log `phone: invoker op=1` → Firefox co
    `1080×1404`, `phone: kbd show at y=1476 h=792`; tap ra ngoài (540,250) →
    `phone: invoker op=2` → Firefox trả `1080×2196`, `phone: kbd hide`.
  - Gõ qua bàn phím OS (tap toạ độ phím): `q w Shift+a Backspace` → `in=[qw]`;
    trang số `1 $ ? ! %` → `in=[qwawAA1$?!%]`; Telex `v i e e t j space Shift+a s
    space` → log `phone: key … buf=[việt]`, `[việt Á]`, `[việt Á ]`, tiêu đề
    `in=[việt Á ]`. Nút `VI` bật/tắt Telex và ghi `/opt/state/kb_vi`; nút `123/ABC`
    đổi trang; phím chức năng/backspace/enter/space chạy đúng state machine OS.
  - Clipboard: tap icon clipboard (837,1542) → `phone: tool clipboard total=10`, panel
    clipboard OS vẽ bằng `kb_clip_draw`; chọn mục 0 → `phone: clip paste idx=0
    buf=[việt Á /opt/storage/Wallpaper/a4024e8d539bd8dd0a1aab19187a680a.jpg]` — mục
    mới nhất trong clipboard dùng chung của OS trên máy.
  - Cuộn: vuốt `(540,1200)→(540,500)` 260 ms → `touch: scroll start (540,1200)`,
    `touch: scroll end dy=-700 notches=4 dur=261ms vy=2589px/s` rồi fling → tiêu đề
    `scroll=395 → 658 → 1053`; vuốt ngắn `(300,1200)→(300,900)` → 1 nấc, `scroll=526`.
  - Cử chỉ OS: cạnh trái `(20,1200)→(400,1200)` → `touch: gesture back -> Alt+Left`;
    đáy `(540,2300)→(540,1900)` → `touch: gesture home -> exit app (swipe up)` →
    harness `=== stop requested by run.stop` / `=== done`, 0 tiến trình còn lại,
    `/opt/state/after_app` được shell OS tiêu thụ (`/tmp/shell.log`: `home handoff`);
    vuốt giữ 250+500 ms → `gesture recents -> exit app (swipe+hold)`; đỉnh
    `(540,60)→(540,500)` → `gesture control -> exit app (top swipe)`; vuốt phải dải
    Home → `gesture prev -> exit app (bar swipe right)`.
  - Sửa lỗi trong lúc kiểm chứng: (a) cuộn nội dung chưa dời con trỏ XTest về điểm
    chạm nên bánh xe rơi vào cửa sổ bàn phím → thêm `move_ptr(x,y)` khi bắt đầu chạm
    nội dung; (b) chiều bánh xe bị ngược (offset tăng phải phát nấc 5) → đổi lại;
    (c) chữ hoa bị XKB hạ thành chữ thường → giữ Shift_L khi gửi codepoint hoa.
- **Giới hạn / ghi chú:** một ngón (slot 0), chưa có pinch-zoom; trang không nhận
  `touchstart` (`touch=false`, chỉ nhận chuột + bánh xe XTest); phím emoji/globe chỉ
  hiện toast (OS chỉ có tiếng Anh + Telex); mic cần `/usr/bin/nova-kb-voice` trong
  chroot (chưa có → toast lỗi); hàng phím 4 nằm trong dải cử chỉ đáy của OS nhưng chạm
  ngắn vẫn thành click UI (đã kiểm tra phím Space); vẫn không có WM (cửa sổ
  override-redirect); thời gian mở máy đo được ~5–7 s chủ yếu do Firefox khởi động,
  chưa đo lại cold boot; đã dọn file tạm trên máy, trả `/opt/state/kb_vi=0`, `url` về
  Wikipedia tiếng Việt, xoá `after_app`/`run.stop`.

## 11. Giao diện Firefox (port firefox-ios/Fenix sang Rust) — 2026-12-19 ~21:10 UTC+7

- **Yêu cầu:** user gửi 5 ảnh chụp Firefox Android (Fenix) → «UI lại trình duyệt như
  hình ảnh và đặt về tên gốc là Firefox», rồi «port lại
  https://github.com/mozilla-mobile/firefox-ios sang rust từ dự án Nova Browser đổi
  thành Firefox».
- **Sản phẩm:** `tools/firefox-rs` — package Rust **`firefox-ui`** (`Cargo.toml`,
  `[lib] name="firefox_ui"`, `crate-type=["staticlib"]`, release `opt-level="z"` + LTO
  + `panic=abort` + strip), `src/lib.rs` (~2.400 dòng), `native/main.c` (gọi
  `firefox_ui_main(argc, argv)`), `native/ffx.c` (≈500 dòng cầu X11/XTest/thành phần
  OS), `assets/` (`firefox.rgba` logo 128×128, 7 favicon 96×96, `icon.rgba` 64×64),
  `build.sh`. `build.sh`: `cargo build --release --target aarch64-unknown-linux-musl`
  → put `.a` + C lên `$BASE/rust/` → clang trong chroot link với `nova_ui_x11.c`,
  `nova-kb.c`, `nova-clipboard.c`, `nova-status.c`, `nova-home-indicator.c`
  `-lX11 /usr/lib/libXtst.so.6 -lm` → `$BASE/firefox-ui` (2.342.440 B).
- **Kiến trúc (một tiến trình X11 `firefox-ui` trong chroot, override-redirect,
  không WM):** 6 cửa sổ: 0 `firefox-statusbar` (0,0 1080×72), 1
  `firefox-home-indicator` (0,2268 1080×72), 2 `firefox-ui` (0,72 1080×2196 — Home,
  Menu, Cài đặt, Thẻ, Danh sách), 3 `firefox-topbar` (0,72 1080×156), 4
  `firefox-bottombar` (0,2040 1080×228), 5 `firefox-keyboard` (0,1476 1080×792).
  - **Rust (`lib.rs`):** toàn bộ giao diện + state machine màn hình `Home / Browser /
    Menu / Settings / Tabs / List`; vẽ bằng primitive OS `nv_fill/nv_rrect/nv_text/
    nv_icon` (Roboto + Material Icons + theme token, nền `#1c1b1f`), ảnh RGBA nhúng
    `blit_rgba`, ảnh chụp trang `blit_u32`; bàn phím OS (`kb_layout/kb_draw/
    kb_draw_toolbar/kb_hit/kb_tool_hit/kb_clip_*` + `kb_telex_key` + `kb_telex_backspace`
    + 2 bảng `kb_layout` trang `123/ABC`), Telex bật/tắt ghi `/opt/state/kb_vi`, dán
    clipboard OS (`/opt/state/clipboard.d`), mic `kb_voice_poll`; tiêm chữ vào trang
    bằng XTest (`inject_diff`, pool keycode, Shift cho chữ hoa, `ffx_focus_firefox()`
    trước khi tiêm); client Marionette TCP `127.0.0.1:2828` (`WebDriver:NewSession` →
    `Marionette:SetContext chrome` → `WebDriver:ExecuteScript` cho `navigate/new_tab/
    close_tab/select_tab/go_back/go_forward/reload/JS_STATE` và
    `WebDriver:ExecuteAsyncScript` cho truy vấn Places); toast 2,2 s; tự về Home khi
    tab trở lại `about:blank` không có lịch sử (`!can_back`, chờ `pending_until` 2500 ms
    khi `open_url`, 1500 ms khi `new_tab`).
  - **Cầu C (`native/ffx.c`):** `ffx_open/width/height/set_pix/create/map/unmap/
    raise/move/put` (XPutImage từ buffer chung theo gốc cửa sổ), `ffx_poll` trả loại
    event 1 chạm chuột (ButtonPress), 2 invoker `_MB_IM_INVOKER_COMMAND`, 3 Expose, 4
    MapNotify cửa sổ lạ; `find_firefox()` chọn cửa sổ viewable lớn nhất ≥300×300 có
    class chứa `firefox`/`navigator`; `ffx_firefox_fit(x,y,w,h)` (0/1/2) +
    `ffx_focus_firefox()`; `ffx_capture(out,w,h)` (XGetImage lấy mẫu → 0x00RRGGBB, phải
    chụp **trước** khi cửa sổ UI che vì X không có backing store); `ffx_kc_for_keysym/
    ffx_key_tap/ffx_shortcut`; `ffx_draw_status` (`nova-status.c`), `ffx_draw_bottom`
    (`nova-home-indicator.c`), `ffx_voice_toggle/poll` (`nova-kb-voice.h`),
    `ffx_clip_add_text` (`nova-clipboard.c`).
  - **Phía Gecko:** `tools/display-bridge/phone/userChrome.css` ẩn toàn bộ chrome
    desktop (`#titlebar,#TabsToolbar,#toolbar-menubar,#PersonalToolbar,#nav-bar,
    #navigator-toolbox,#sidebar-box,#fullscr-toggler,#browser-bottombox,#statuspanel,
    #findbar,#tabbrowser-tabs,…`, zero margin/padding, `#browser/#tabbrowser-tabbox/
    #tabbrowser-tabpanels{height:100vh}`) → nội dung web chiếm trọn cửa sổ Firefox
    `(0,228) 1080×1812` (hoặc `1080×1248` khi có bàn phím). `user.js`: bỏ
    `remote.active-protocols=0` (bản cũ chặn Marionette), thêm `marionette.port=2828`;
    giữ UA Android Firefox 153, `devPixelsPerPx=2.16`, `touch=true`,
    `ui.primaryPointerCapabilities=1`, `browser.tabs.inTitlebar=0`, prefs tốc độ.
  - **`harness.sh` phone:** `IMENV=""`, `MARIONETTE="--marionette
    -remote-allow-system-access"`, chạy `nova-touch` + `$BASE/firefox-ui run.stop
    gesture.log > $BASE/phone.err &`, Firefox stdout/stderr → `$BASE/ff.err`; watcher
    phone chỉ log `WIN id=… name="…"` (không resize); cleanup/pre-kill thêm `firefox-ui`.
    `deploy.sh`: đẩy thêm `user.js`/`userChrome.css` vào `$BASE/profile` và gọi
    `sh tools/firefox-rs/build.sh` sau khi build `os/`. Log UI tiền tố `firefox: `
    trong `gesture.log`.
  - **Đổi tên:** `/opt/apps/novabrowser/app.conf` → `NAME=Firefox`, `ICON=F`,
    `VERSION=0.0.1`; `assets/icon.rgba` thay icon Firefox 64×64. `nova-shell` đang
    chạy giữ danh sách app cũ (`state.txt`: `14 novabrowser NovaBrowser`) vì
    `shell_scan_apps()` chỉ chạy lúc khởi động/sau cài-gỡ — không giết shell; lần khởi
    động shell kế tiếp sẽ hiện **Firefox**.
- **Các màn (theo 5 ảnh Fenix, tiếng Việt, theme tối):**
  - **Home:** logo Firefox 112×112 @(346,212) + chữ «Firefox» @(472,234); lưới lối tắt
    2×4 (tile 160×160 bo 38 @ x=147+268·c, y=466/778): Google, Skyscanner, Traveloka,
    Facebook, YouTube, Amazon, Wikipedia, «Thêm lối tắt» (+); pill «Trình theo dõi bị
    chặn: 1» (238..842, y 1115..1211); thanh địa chỉ pill 1032×120 y 2016..2136; toolbar
    y 2202: back/forward (mờ), tìm kiếm, «…» (menu), badge thẻ.
  - **Browser:** top bar 156 px nền `#1b1a1f`: hamburger (64,150) → menu; pill 692×96
    (y 102..198) khoá + domain; nút xanh «Đăng nhập» `#1e6be0` (824..1048). Bottom bar
    228 px: hàng 1 (2040..2148): chia sẻ/sao chép địa chỉ (64,2094), pill 936×96 khoá +
    domain giữa, reload (1006,2094); hàng 2: back (108), forward (324), «+» (540), «…»
    (756), badge thẻ (972) — back/fwd mờ khi không có lịch sử.
  - **Menu (bottom sheet):** thẻ bo 56 từ y 1236; khi mở từ Browser, nền là ảnh chụp
    trang hiện tại (540×906) phủ tối (blend `#0c0b10` alpha 168); thẻ «Đặt Firefox làm
    trình duyệt mặc định của bạn» + nút X (992,1322); thẻ 4 lối tắt Dấu trang / Lịch
    sử / Tải xuống / Mật khẩu (icon Material, x=171+246·i); thẻ Đăng nhập + Cài đặt.
  - **Cài đặt:** «Cài đặt» + nút «Xong» (876..1044, y 152..248); thẻ mặc định; mục
    TÀI KHOẢN («Đồng bộ hóa và lưu dữ liệu»); TỔNG QUÁT 9 dòng (Duyệt, Tìm kiếm:
    Google, Thẻ mới, Trang chủ, Giao diện, Thanh địa chỉ, Thông báo, Quyền riêng tư và
    bảo mật, Xoá dữ liệu duyệt web). «Xong» trả về Browser nếu mở từ Browser, ngược lại
    Home.
  - **Thẻ (tabs tray — lưới nhiều thẻ theo ảnh thiết kế):** lưới 2 cột × 3 hàng, thẻ
    473×504 bo 28 @ x=46/561, y=168+596·hàng (6 thẻ/trang, trang chứa thẻ đang chọn):
    thẻ thường viền mỏng `#413e48` 3 px; thẻ đang chọn viền gradient conic dày 9 px nới
    ngoài thân (bán kính 38, 23 mốc màu đo từ ảnh: tím oải hương → hồng đào → cam san
    hô → tím sẫm). Ảnh xem trước: tab Trang chủ vẽ trang chủ thu nhỏ (thẻ cập nhật
    gradient dọc `#3c3b41`→`#56545c` 176 px bo 24 có nút × 44 px + nút tím «Tìm hiểu
    thêm» + 3 dòng chữ 24 px; lưới 4×2 lối tắt 70×70 r18, tên 24 px), tab web dùng ảnh
    chụp 300×504 fit giữa hoặc khung giữ chỗ. Dưới mỗi thẻ: logo Firefox 47 px + tên
    đậm 49 px giãn chữ 3 px («Trang chủ»…), canh giữa. Segmented «Riêng tư | Thẻ |
    Đồng bộ hóa» y 1968..2083 (track `#1a1822`, pill «Thẻ» 124×92 `#121214`, chữ đậm
    50 px); 3 nút tròn r=62 tâm y 2208: thùng rác (131, glyph nét mảnh tự vẽ), «+»
    (539), tích tím `#b194ff` (948, glyph tích nét tròn dày tự vẽ). Chữ khay Thẻ dùng
    `nv_text_px`/`nv_textw_px` (+`_sp` giãn chữ) của OS — cỡ pixel tường minh, không
    đụng `/opt/state/font_scale`. Chạm thẻ (kể cả nhãn) → chọn thẻ; pill «Thẻ» không
    làm gì, «Riêng tư»/«Đồng bộ hóa» → toast «Chỉ hỗ trợ thẻ thường».
  - **Xem trước giao diện trên host:** `tmp/uiprev/` (ngoài repo) dựng `lib.rs` +
    `nova_ui_x11.c` thật (MinGW gcc + rustc, font Roboto/MaterialIcons) → `prev.exe`
    xuất `tabs0..3.png` 1080×2340 (2 thẻ Trang chủ giống ảnh, Trang chủ + web, 5 thẻ,
    6 thẻ) — đối chiếu số đo với ảnh tham chiếu trước khi deploy; chưa deploy lên máy
    (thiết bị không phản hồi RNDIS/SSH).
  - **Danh sách Dấu trang / Lịch sử (màn mới, kiểu Fenix):** header back (72,150) +
    tiêu đề; tối đa 14 dòng × 136 px từ y 252: tile 104×104 bo 30 + icon sao/đồng hồ
    `#c4a7ff`, tiêu đề 2×, domain 1×; chạm dòng → mở URL trong Browser; chạm back → về
    màn trước (Browser/Home). Dữ liệu hỏi Places qua Marionette: `ChromeUtils.
    importESModule("resource://gre/modules/PlacesUtils.sys.mjs")` →
    `promiseDBConnection().execute("SELECT … FROM moz_bookmarks b JOIN moz_places p …
    ORDER BY b.dateAdded DESC LIMIT 24")` (Dấu trang) / `FROM moz_places p WHERE
    p.hidden=0 AND p.last_visit_date>0 ORDER BY p.last_visit_date DESC LIMIT 24` (Lịch
    sử), trả `title\u001c url\u001d…`; Rust lọc `place:`/`javascript:`. «Tải xuống» →
    `about:downloads`, «Mật khẩu» → `about:logins` (trang Firefox thật, tự focus ô nhập
    → invoker op=1 bật bàn phím OS).
- **Kiểm chứng trên máy thật (xorg-shadow, launch 1797685114, 1797685683, 1797686209,
  1797686550, 1797687159, 1797687843, 1797688064, 1797688351; điều khiển bằng
  `tools/vtouch.c` trên `/dev/input/event6` + `nova-touch` thứ hai trong chroot; ảnh
  chụp `xwd -root` → `tmp/xwd2png.py` → `tmp/probe.py`/`tmp/ascii.py` vì model không
  nhận ảnh):**
  - Khởi động: `LAUNCHED at 1797685114 tile=667,1322` → `firefox: start 1080x2340
    status=72 bottom=72 vi=1` → `marionette connected` → Firefox `(0,228) 1080×1812`
    ↔ `(0,228) 1080×1248` khi bàn phím hiện (`firefox window -> 0,228 1080x1248`,
    `kbd show/hide`).
  - Home: pill → `toast [Trình theo dõi bị chặn: 1]`; lối tắt Wikipedia → `home shortcut
    Wikipedia -> https://www.wikipedia.org`, `navigate [https://www.wikipedia.org]
    ok=true`; trang tự focus ô tìm kiếm → `invoker op=1` → `kbd show`; chạm nội dung →
    `invoker op=2` → `kbd hide`; ảnh chụp Browser: (936,150) `#1e6be0`, (540,2070)
    `#2a2930`, trang `#ffffff`.
  - Browser: `back` → tiêu đề «Việt Nam – Wikipedia tiếng Việt — Mozilla Firefox»;
    `forward` → «Wikipedia — Mozilla Firefox»; `reload ok=true` + toast «Đang tải
    lại…»; chia sẻ → toast «Đã sao chép địa chỉ» + mục clipboard OS mới `14 1
    https://vi.wikipedia.org/wiki/Vi%E1%BB%87t_Nam` (`/opt/state/clipboard.d/14.txt`);
    «Đăng nhập» → toast «Đăng nhập Firefox chưa được hỗ trợ»; «+» → `new tab from=Tabs
    n=1` → Home; badge thẻ → `open tabs from=Browser n=1 preview=true` (chụp trang
    300×504, thẻ gradient + preview + nhãn); chạm thẻ → Browser; thùng rác →
    `close tab sel=1 n=2 multi=true`; check → Browser; đóng thẻ cuối → `close tab
    sel=0 n=1 multi=false` → Home (probe nền `#1c1b1f`, logo `#795ff0`, pill `#2a2930`).
  - Menu/Cài đặt: `open menu from=Browser page_preview=true` (nền ảnh trang thật);
    thẻ đăng nhập → toast; thẻ mặc định → toast «Firefox đã là trình duyệt mặc định»;
    `open settings from=Browser` → `settings done -> Browser`; từ Home →
    `settings done -> Home`; dòng khác → toast «Tính năng đang được phát triển»; đóng
    bằng X (992,1322) và chạm nền → `menu close -> Home`.
  - Lối tắt menu: «Tải xuống» → `about:downloads` (tiêu đề «Downloads — Mozilla
    Firefox»); «Mật khẩu» → `about:logins` («Passwords — Mozilla Firefox», invoker
    op=1 → bàn phím); «Dấu trang» → `open list kind=0 raw_len=318`, `list items=4`
    (4 bookmark mặc định), render 4 dòng, chạm dòng 0 → `list open idx=0
    url=[https://www.mozilla.org/about/]` → «Learn about Mozilla — Mozilla Firefox»;
    «Lịch sử» → `open list kind=1 raw_len=3117`, `list items=24`; back (72,150) →
    `list close -> Browser` (probe `#1e6be0`).
  - Ô địa chỉ/bàn phím: chạm ô địa chỉ Browser → `edit from=Browser` + `kbd show`
    (prefill `https://www.mozilla.org/en-US/about/`), Enter → `commit […] -> […]`,
    `navigate […] ok=true`, `kbd hide`; «Thêm lối tắt» Home → `edit from=Home`; nút
    clipboard (837,1542) → `tool clipboard total=11`, chọn dòng 0 →
    `clip paste idx=0 buf=[https://vi.wikipedia.org/wiki/Vi%E1%BB%87t_Nam]`; phím VI
    (229,2175) → toast «Telex: tiếng Việt tắt», `key label=VI code=8 … vi=0`,
    `/opt/state/kb_vi=0`; Enter → commit URL đã dán → navigate; ô địa chỉ rỗng + Enter →
    `kbd hide` (không điều hướng); Home back/forward → toast «Không có trang trước» /
    «Không có trang tiếp theo».
  - Người dùng thật chạm màn hình trong lúc test: gõ `qeapp.xtgem.com` → `commit
    [qeapp.xtgem.com] -> [https://qeapp.xtgem.com]`, `navigate … ok=true`, thấy lịch
    sử «My personal page»; cử chỉ Home (vuốt từ đáy 526,2339) và Control (vuốt đỉnh) →
    `touch: gesture … -> exit app` → harness `=== stop requested by run.stop` /
    `=== done`, `firefox: stop`.
- **Lỗi đã sửa trong lúc kiểm chứng:** (a) Firefox thoát 1–2 s sau `FIREFOX_START` do
  tiến trình Firefox test khác giữ `profile/lock`/`.parentlock` → giết tiến trình lạ,
  xoá lock; (b) menu mở từ Browser chỉ thấy nền đen vì XGetImage sau khi UI che → chụp
  trong `open_menu()` trước `sync_windows()` (chỉ khi `!kbd_visible`); (c) preview Thẻ
  bị kéo giãn/cắt và nhãn đè thẻ → chụp 300×504 tỉ lệ gốc + blit aspect-fit giữa +
  dời logo/nhãn xuống y 752–764; (d) `const` trong ExecuteScript lỗi redeclaration →
  `var`; thiếu focus Firefox khi tiêm XTest → `ffx_focus_firefox()`; `auto-home` bắn
  nhầm lúc trang đang chuyển hướng (tìm kiếm Wikipedia) → guard `!can_back` +
  `pending_until` + log chẩn đoán; (e) `about:bookmarks`/`about:history` không tồn tại
  trên Firefox ESR desktop («Problem loading page»), tài liệu `chrome://…/places/
  *Sidebar.xhtml` render trắng trong tab → làm màn List native Rust hỏi Places;
  (f) `db.execute` từ chối SQL chứa `LIKE` (`Sqlite.sys.mjs`: «Please enter a LIKE
  clause with bindings») → bỏ `NOT LIKE 'place:%'`, lọc trong Rust; (g) `nova-touch`
  thứ hai báo «cannot open display» khi chạy trước lúc Xorg tạo socket → chờ
  `/opt/geckoroot/tmp/.X11-unix/X0`.
- **Giới hạn / ghi chú:** Đăng nhập/Đồng bộ hóa/«Đặt làm trình duyệt mặc định» chỉ
  hiện toast (chưa có Firefox Account/UI đặt mặc định); segmented «Riêng tư»/«Đồng bộ
  hóa» trong Thẻ chỉ toast «Chỉ hỗ trợ thẻ thường»; Danh sách hiển thị 14/24 mục đầu,
  chưa có cửa sổ cuộn riêng (chưa nhận bánh xe trong cửa sổ UI) và chưa có long-press
  xoá mục; Dấu trang/Lịch sử vẽ native còn Tải xuống/Mật khẩu là trang `about:` của
  Firefox; mic cần helper trong chroot (thiếu → toast lỗi); vẫn không WM, chạm trang
  là click chuột XTest (`touch=false`, không pinch); tên app trong danh sách shell chỉ
  đổi sau khi shell khởi động lại (không giết `nova-shell`); đã dọn file tạm trên máy
  (`vtouch.c/.log`, `vtouch2.*`, `shot.xwd`, `proftest`, `os/vtouch`, lock,
  `after_app`/`run.stop`), trả `/opt/state/kb_vi=0`, `mode=phone`,
  `variant=xorg-shadow`, `url` Wikipedia tiếng Việt; giữ 1 mục clipboard 14 (URL đã
  sao chép khi test); chưa flash, chưa commit/push (chỉ `tools/firefox-rs/src/lib.rs`
  đang sửa dở so với commit gần nhất).


## 12. Đổi package Firefox thành `org.mozilla.firefox` (2026-12-20 07:25 UTC+7)

- **Yêu cầu:** “trình duyệt Firefox đổi package org.mozilla.firefox đúng của công ty mozilla”.
- **Cơ chế:** id/package của app trong shell NovaLinux = **tên thư mục** dưới `/opt/apps`
  (`shell_scan_apps`, `tools/shell/shell_core.c`); App Info hiển thị `a->id` ở dòng
  «Package». Không có mã nào hardcode `/opt/apps/novabrowser` (chỉ comment/tài liệu).
- **Thiết bị:**
  - `mv /opt/apps/novabrowser /opt/apps/org.mozilla.firefox` — giữ nguyên `app.conf`
    (`NAME=Firefox`, `EXEC=run.sh`, `ICON=F`, `VERSION=0.0.1`), `run.sh`
    (`exec /opt/state/novabrowser-gecko/harness.sh`) và `assets/icon.rgba`; đường dẫn
    runtime `/opt/state/novabrowser-gecko` giữ nguyên.
  - Cập nhật state theo id cũ: `/opt/state/home_layout` (`1 0 2 org.mozilla.firefox`
    — giữ nguyên ô lưới trang 1 hàng 0 cột 2), `/opt/state/home_order` (dòng 15),
    `/opt/state/files_recent` (`/opt/apps/novabrowser*` → `/opt/apps/org.mozilla.firefox*`).
    `home_dock`, `dock`, `folders` không chứa id cũ.
  - Kích hoạt quét lại **không giết `nova-shell`** (pid 1368): app đang chạy foreground
    được dừng mềm (`touch run.stop` → `=== done 1797726117`); luồng handoff về shell gọi
    `shell_scan_apps()` (`shell_core.c:1672`). Chạm `/opt/state/home_layout` sau đó để
    `home_model_sync` dựng lại mô hình lưới theo khoá mới.
- **Kiểm chứng:**
  - Dump debug `state` (ghi `/opt/state/debug/state.txt`): `apps=20`, dòng
    `14 org.mozilla.firefox Firefox run.sh`.
  - Mở lại qua tile của shell (`launch_via_shell.sh 667 1322`): `LAUNCHED at
    1797726242. tile=667,1322`; `XORG_OK pid=27847 at 1797726243`,
    `FIREFOX_START pid=27865 at 1797726243`, `WIN id=6291460 at 1797726247.
    name="Việt Nam – Wikipedia tiếng Việt — Mozilla Firefox"` — app chạy từ package mới.
- **Repo:** cập nhật comment/README trỏ package mới: `README.md` (mục Trình duyệt
  Firefox), `build/make_rootfs.sh`, `tools/display-bridge/xorg/{harness.sh,launch_via_shell.sh}`.
  Các dòng lịch sử trong `docs/gecko-phase0-report.md` / `docs/GECKO_BROWSER_ROADMAP.md`
  giữ nguyên; đường dẫn runtime `/opt/state/novabrowser-gecko` **không đổi**.
- **Giới hạn / ghi chú:** màn hình App Info chưa chụp lại (id lấy từ cùng `apps[i].id`
  đã dump ở `state`); `firefox-ui`/`nova-touch`/profile giữ nguyên; chưa flash,
  chưa commit/push.



## 13. Nova Native Userspace (không Alpine): harness Firefox viết lại bằng Rust tĩnh (2026-12-20)

- **Yêu cầu:** “tôi đã loại bỏ Alpine khỏi os vậy nên firefox sẽ phải sửa lại cho phù hợp với os mới này”.
- **Nguyên nhân Firefox không chạy được trên OS mới:** ảnh Nova Native Userspace (PID 1
  `nova-init` Rust) **không có `/bin/sh`, BusyBox, `mount`, `chroot`, `ps`, `date`, `sed`, `awk`**
  trên host. `/opt/apps/org.mozilla.firefox/run.sh` là `#!/bin/sh` → nova-shell `execl()` trả
  ENOENT → `_exit(127)`; `harness.sh` cũng là shell script và gọi các lệnh host không còn tồn tại.
  Rootfs runtime `/opt/geckoroot` (chroot) + state `/opt/state/novabrowser-gecko` + app trong
  `/opt/apps` vẫn còn nguyên trên userdata ext4 (dùng chung giữa ảnh Alpine cũ và OS native).
- **Thiết kế:** `tools/firefox-harness-rs/` — crate Rust `nova-firefox-harness`, bin
  `nova-firefox` = **ELF tĩnh `aarch64-unknown-linux-musl`** (linker `rust-lld` đi kèm toolchain,
  `.cargo/config.toml`; không cần `cc`). Giữ nguyên kiến trúc Gecko/Xorg/UI trong
  `/opt/geckoroot` chạy qua `chroot(2)` (đặt trong `pre_exec` của `Command`), chỉ thay các việc
  harness shell từng làm bằng lệnh host:
  - `mount(2)`/`umount2(MNT_DETACH)` cho proc/sysfs/bind `/opt/state`/tmpfs `/dev` (16m) +
    `/dev/shm` (64m), bind node thiết bị tối thiểu (không bind `/dev/video*`), symlink
    fd/stdin/stdout/stderr, `chmod 666` null/uinput/ptmx; `/proc/self/mountinfo` để kiểm tra
    mountpoint (không cần `mountpoint`).
  - Sinh `xorg.conf` (4 biến thể `xorg-shadow|glamor|plain|swcursor`), chạy `Xorg :0` / `Xvfb :1` /
    `weston` (XDG_RUNTIME_DIR/LIBSEAT_BACKEND/WESTON_CONFIG_FILE), poll `xrandr --query` tới khi
    sẵn sàng, ép layout `DSI-1 1080x2340` + tắt `Virtual-1` (4 vòng), log giữ nguyên định dạng
    `XORG_OK pid=… at …`, `XRANDR screen=… at …`, `XOR/XVFB_DIED`, `WESTON_OK`.
  - Chạy trong chroot: `nova-touch` + `firefox-ui` (chỉ mode phone, trừ weston),
    `firefox-esr` (phone: `--marionette -remote-allow-system-access --width 504 --height 1025
    about:blank`; kiosk/window như cũ; env `HOME`, `DISPLAY`/Wayland, `MOZ_X11_EGL=0`,
    `LIBGL_ALWAYS_SOFTWARE=1`, `GDK_BACKEND=x11`, `NO_AT_BRIDGE=1`, `DBUS_SESSION_BUS_ADDRESS=disabled:`).
  - `use_helper` (Phase 0): `mkfifo osk.fifo`, `nb_helper daemon`, đọc `KB=`/`MOUSE=` từ
    `osk.fifo.nodes`, chạy `$BASE/vtouch` trên host, dò input `NovaVirtualTouch` thành `UT` —
    giống harness.sh; dò touch `NVTCapacitiveTouchScreen` (fallback `/dev/input/event1`).
  - Watcher thread `xdotool` (log `WIN id=… name="…"` khi đổi tiêu đề, `FIT …` cho mode khác
    phone), chờ `run.stop` hoặc Firefox thoát, cleanup đúng thứ tự cũ (helper/vtouch → Firefox
    TERM 4 s → KILL → Xorg TERM 3 s → KILL và chờ hẳn → nova-touch/firefox-ui → quét tiến trình
    sót → xoá `osk.fifo*`, `run.lock`, log `=== done <ts>`).
  - Log giữ tương thích harness.sh: `=== run mode=… variant=… url=… start_url=…`,
    `DEV restricted: … video_nodes=…`, `nodes KB=… MS=… TOUCH=… UT=… helper=…`,
    `FIREFOX_START pid=… mode=… WxH url=…`, `=== stop requested by run.stop at …` /
    `=== firefox exited at …`, `--- cleanup …`, `=== done …`.
  - `src/core.rs` (thuần, không unix) + `src/lib.rs`: `xorg_conf`, `parse_screen_q`,
    `mountinfo_has`, `cmdline_from_bytes`, `parse_helper_nodes` để test trên host.
- **Cài đặt (khi có kênh SSH tới `/opt`):** `tools/firefox-harness-rs/deploy.sh` (build + đẩy)
  đặt `$BASE/nova-firefox` (755) và ghi `/opt/apps/org.mozilla.firefox/app.conf`
  `EXEC=/opt/state/novabrowser-gecko/nova-firefox` (đường dẫn tuyệt đối — `shell_launch()`
  `access(X_OK)` rồi `execl()` thẳng ELF, không qua `/bin/sh`; ELF tĩnh chạy được cả trên ảnh
  Alpine cũ lẫn OS native vì `/opt` dùng chung). `run.sh` cũ giữ nguyên làm fallback legacy.
  `deploy.sh` tự nhận chế độ: nếu `/opt/apps` chưa có (NovaLinux Recovery) thì mount
  `/dev/mmcblk0p87` (ext4, root chính là `/opt`) tại `/mnt/u`, ghi vào đó rồi `sync` +
  `umount`; nếu `/opt/apps` có sẵn thì ghi thẳng `/opt`.
- **Kiểm chứng offline:**
  - `cargo test --lib`: 7/7 test pass (`parse_screen_q` 2, `mountinfo_has`, `xorg_conf` 2,
    `cmdline_from_bytes`, `parse_helper_nodes`).
  - `xorg_conf` Rust **trùng từng byte** với `write_xorg_conf` của `harness.sh` (diff 0 dòng) cả
    khi không có và khi có đủ `oskbd`/`osmouse`/`utouch`.
  - ELF: 489.632 B, `aarch64` (machine 183), không `PT_INTERP` (tĩnh), không chuỗi `alpine`/`/bin/sh`.
  - `tools/firefox-harness-rs/build.sh` chạy từ gốc repo: test + build OK, 0 cảnh báo.
- **Ghi chú kèm theo (đã sửa từ trước, cùng đợt):** `harness.sh`/harness Rust phone dùng
  `START_URL=about:blank` (hết cảnh vào Wikipedia trước rồi mới chuyển hướng);
  `tools/firefox-rs/src/lib.rs` thêm chặn điều hướng đang chờ (`pending_url`, `flush_nav`,
  `same_page`, log `nav settled …`) và kênh debug `$BASE/dbg.cmd` (`text` / `eval <js>` /
  `chrome <js>` / `open <url>` ghi vào `gesture.log`).
- **Triển khai (2026-12-20 ~09:10 UTC+7, qua SSH của NovaLinux Recovery — máy lúc đó ở
  recovery initramfs Alpine):** recovery không mount userdata nên đã mount `/dev/mmcblk0p87`
  (ext4, chính là `/opt`) tại `/mnt/u`: copy `nova-firefox` vào
  `/opt/state/novabrowser-gecko/nova-firefox` (755, sha256
  `00bf5dd41a0b52b10758ace529ec6bd0934962c48c3ae4d35abdb1c2ceada802` khớp bản build), ghi
  `/opt/apps/org.mozilla.firefox/app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox`;
  build lại `firefox-ui` (bug Wikipedia-first + kênh debug `dbg.cmd`, `libfirefox_ui.a` 08:12)
  trong chroot `/mnt/u/geckoroot` (bind `/mnt/u/state` → `/opt/state`, proc, dev, clang trong
  rootfs) → `$BASE/firefox-ui` 2.356.328 B. `sync` + umount sạch, không còn mount sót.
  Chưa test chạy thực tế trên ảnh native (máy đang ở recovery); chưa flash, chưa commit/push. Ghi chú: ảnh native build lúc 09:04 đã thêm `/bin/sh` (dash tĩnh, `build/build_dash.sh`) để app `run.sh` mở được, nhưng host vẫn không có BusyBox/mount/chroot/ps/date/xrandr/xdotool nên `harness.sh` vẫn không chạy; `nova-firefox` không phụ thuộc dash hay các lệnh host đó.
