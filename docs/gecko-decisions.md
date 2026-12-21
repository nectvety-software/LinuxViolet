# Quyết định cấu hình — NovaBrowser (Gecko fork) trên NovaLinux

> Append-only. Ghi lại câu trả lời của người dùng và các quyết định phát sinh
> từ số đo Phase 0. Tài liệu lộ trình: `docs/GECKO_BROWSER_ROADMAP.md`.

## 2026-12-19 07:04 UTC+7 — Chốt cấu hình Giai đoạn 0

Người dùng trả lời 5 câu hỏi cấu hình (§6 lộ trình):

| # | Câu hỏi | Quyết định |
|---|---|---|
| **Q1** | Cấp độ phân nhánh (fork) | **L1 — phân nhánh gói**: dùng bản Firefox ESR (Alpine aarch64) trong `/opt/geckoroot` + branding/policies/prefs/overlay của repo; **mục tiêu chuyển sang L2 — phân nhánh mã nguồn ở Giai đoạn 1**; **loại bỏ L3** (phân nhánh sâu UI/widget backend) |
| **Q2** | Hệ thống hiển thị (display backend) | **A — Xorg + fbdev + libinput**: kiểm thử sơ bộ ở Giai đoạn 0; **đánh giá phương án B — Wayland/`wl_shm` ở Giai đoạn 1** |
| **Q3** | Mã nguồn Firefox | **A — ESR mới nhất** khả dụng (Alpine aports / mozilla-esr); ghim tag + sha256 trong `tools/gecko/source.lock` khi làm Phase 1 |
| **Q4** | Phạm vi giao diện người dùng | **A — giao diện Firefox nguyên bản (stock)** + tùy chỉnh thương hiệu/thiết lập/chính sách (tên/icon NovaBrowser, policies.json/autoconfig/prefs, trang chủ, tải xuống, tắt telemetry/updater/Pocket/ads) + một số tinh chỉnh nhỏ; không viết lại chrome |
| **Q5** | Media & bàn phím ảo | **A — codec mã nguồn mở tích hợp** (Opus/Vorbis/VP8/VP9/AV1), **không DRM** (không Widevine; H.264/AAC không thêm qua ffmpeg); **bàn phím ảo qua `uinput`**, **XTest** làm phương án dự phòng |

### Hệ quả trực tiếp cho Giai đoạn 0

- Sản phẩm Phase 0 = Firefox ESR (gói Alpine aarch64 trong `/opt/geckoroot`)
  chạy qua display bridge **A: Xorg + `xf86-video-fbdev` + `xf86-input-libinput`**
  trên `/dev/fb0` 1080×2340, render phần mềm (WebRender SWGL), input chạm từ
  evdev và bàn phím ảo qua `/dev/uinput` (kiểm `CONFIG_INPUT_UINPUT`; nếu thiếu
  thì XTest dự phòng).
- Không dùng L3, không viết chrome mới; UI giữ stock Firefox, chỉ áp
  policies/prefs/branding ở Phase 1/2.
- Không thêm ffmpeg/H.264/AAC/DRM; media = codec mở builtin.
- Phase 1 sẽ đánh giá thêm phương án B (Wayland/`wl_shm`) song song việc fork
  mã nguồn L2 (ESR) và chỉ đổi backend nếu số đo tốt hơn rõ rệt.

### Việc Phase 0 phải trả lời (ghi tiếp vào tài liệu này khi có số đo)

- [ ] Gói Alpine `firefox`/`firefox-esr` aarch64 (ESR mới nhất) có sẵn không,
      phiên bản + dung lượng giải nén?
- [ ] Xorg + fbdev dựng được màn 1080×2340 + touch libinput không? (log
      Xorg, ảnh PPM)
- [ ] Firefox hiển thị được trang HTTPS tiếng Việt qua bridge, render SWGL?
- [ ] Đường gõ URL: `/dev/uinput` có tồn tại và gõ được không? (nếu không:
      XTest)
- [ ] Số đo: khởi động, mở example.com / vi.wikipedia, tổng RSS, CPU rảnh,
      cuộn; so ngân sách (khởi động ≤ 8 s, example ≤ 6 s, RSS ≤ 600 MB với 1
      content process)?
- [ ] Khảo sát build source L2: aports/ESR, clang/lld/node/nasm/python, đĩa,
      RAM, thời gian ước tính.
- [ ] Kernel có `CONFIG_INPUT_UINPUT`? seccomp/userns (để dành Phase 2 nhưng
      ghi nhận nếu thấy sớm).

## 2026-12-19 10:15 UTC+7 — Kết quả Phase 0 (điền các mục trên; append-only)

Nguồn số đo: `docs/gecko-phase0-report.md` (ảnh `docs/gecko-phase0/`). Ghi
ngày/ký: Phase 0 hoàn tất ngày 2026-12-19; người thực hiện: phiên agent
WorkBuddy (Phase 0 Gecko feasibility spike), phối hợp thiết bị với agent ZCode
đang làm nhánh boot-screen (không đụng file của nhau).

| Mục checklist Phase 0 | Kết quả |
|---|---|
| Gói Alpine `firefox`/`firefox-esr` aarch64 | **Có** — `firefox-esr 153.8.0-r0` (community v3.25), sha256 apk `b3d5e602…3eb3a269`; `/opt/geckoroot` 1,3 GB / 254 gói; 252 apk cache ở `/opt/apkcache` (388,6 MB); ghim URL+sha256 ở `tools/display-bridge/source.lock`, script `fetch-geckoroot.sh` |
| Xorg + fbdev 1080×2340 + touch libinput | **fbdev THẤT BẠI** (`no screens found`) → dùng **A′: Xorg modesetting (DRM/KMS)** với `modesetting_drv.so` vá prop MSM `topology_control` BITMASK (patch `tools/display-bridge/xorg/patches/0001-…patch`, sha256 `683c6cc4…`); `xrandr` DSI-1 1080×2340 + Virtual-1 off; touch qua `xf86-input-evdev` + thiết bị ảo `vtouch`; B (weston 16.0.0 pixman) THẤT BẠI (`!weston_drm_format_array_find_format`) |
| Firefox HTTPS tiếng Việt qua bridge, SWGL | **Đạt** — example.com, vi.wikipedia.org (Việt Nam – Wikipedia tiếng Việt), vnexpress.net; font Noto/DejaVu OFL; render phần mềm (`gfx.webrender.software=true`, `MOZ_X11_EGL=0`, `LIBGL_ALWAYS_SOFTWARE=1`, `GDK_BACKEND=x11`); không có WM → FIT cửa sổ 1080×2340 bằng xdotool; kiosk không mở omnibox → dùng chế độ `window` cho test omnibox |
| Đường gõ URL | **`/dev/uinput` ĐẠT** (`CONFIG_INPUT_UINPUT=y`): `nb_helper` tạo bàn phím `NovaBrowser OSK` + con lăn `NovaBrowser Wheel`; gõ `Nova 123` vào ô input → tiêu đề `T[Nova 123] — Mozilla Firefox`; `ctrl+l` + `example.com` + `enter` → `Example Domain — Mozilla Firefox`. XTest (`xdotool`) có sẵn làm dự phòng, chưa dùng để gõ |
| Số đo (≥2 lần) | Khởi động: cửa sổ hiện **1–2 s** sau `FIREFOX_START` (trước tinh chỉnh 15 s) ✓≤8 s; mở example.com **5 s** ✓≤6 s; vi.wikipedia **4–5 s**; vnexpress (nặng) **12 s** ✗. Tổng RSS: example **760 MiB** (Firefox 681 + Xorg 81), wiki **931 MiB**, vnexpress **1,30 GiB** → **vượt 600 MB** theo RSS; PSS: example 491 MiB (đạt), wiki 645 MiB. CPU 5 s: example 0,14 s = 2,8 % 1 lõi; wiki ~1,2 lõi; vnexpress ~2 lõi. Cuộn (vnexpress): bánh xe −15 → 1,29–1,38 M px đổi; chạm `vtouch` swipe → 1,22 M px đổi. Đã thử `dom.ipc.processCount=1` + tắt telemetry/Pocket/updater/WebExt remote/RDD/network process/ffmpeg (WebExtensions ~102 MB biến mất; còn parent ~405–439 MB, Web Content 90–212 MB, Privileged ~123 MB, Utility 29–45 MB, forkserver ~50 MB, Xorg 81 MB). Nguyên nhân vượt: stock Gecko + SWGL phần mềm + 4 tiến trình phụ; nền `llama-server` 2,9 GB |
| Khảo sát build source L2 | **Đạt khảo sát** — APKBUILD `community/firefox-esr` 153.8.0 (`_releasedate` 2026-11-24, `_llvmver=23`), tar nguồn 768 MiB; host i7-8750H 15,8 GB RAM (còn 3,42 GB), `D:` 5,2 GB trống, có node 22.23.4/nasm 3.01/python 3.13.14/rustc-cargo 1.100.1/gcc MinGW, **không có clang/lld**, WSL bị chặn trong phiên; máy `/opt` còn 95,3 GB + `clang23 23.1.6`/meson/ninja, chưa có cargo/node/nasm trong geckoroot. Ước tính 15–25 GB đĩa, 4–8 h; cần chọn đường build Phase 1 |
| Kernel/config | `CONFIG_INPUT_UINPUT=y`, `CONFIG_SECCOMP=y`, `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_DRM_MSM=y`; `max_user_namespaces=20951` nhưng bubblewrap/Glycin vẫn báo "running without sandbox" (Phase 2 xử lý) |

**Quyết định phát sinh từ Phase 0 (chốt cho Phase 1):**

1. **Backend hiển thị:** chốt **A′ — Xorg modesetting (DRM/KMS) + patch prop
   MSM** thay cho `xf86-video-fbdev` (A nguyên bản không chạy trên kernel 4.14
   này). B (weston) đã thử và thất bại; Phase 1 chỉ đánh giá thêm compositor
   `wl_shm` nếu cần, không chặn tiến độ.
2. **Fork:** giữ **L1** (firefox-esr 153.8.0-r0 trong `/opt/geckoroot` + prefs)
   làm baseline chạy được; **L2 (build nguồn ESR + branding NovaBrowser) là mục
   tiêu Phase 1**, điều kiện: có ≥25 GB đĩa Linux và ≥8 GB RAM cho link (hoặc
   giảm bớt: dừng `llama-server` khi link); nếu không đủ → ADR chuyển
   Phase 1 sang L1 có kiểm soát (policies/prefs/branding gói ngoài).
3. **Mức RAM:** chấp nhận **RSS 760 MB–1,3 GB** (PSS 490–660 MB) cho trang nhẹ
   – trung bình ở Phase 0/1 với stock UI + render phần mềm; Phase 1 thử giảm
   (e10s tắt, bỏ process phụ, L2 bỏ telemetry/updater/WebExtensions) trước khi
   đặt lại ngân sách chính thức. Các ngân sách khác giữ nguyên (khởi động
   ≤8 s, example.com ≤6 s — đều đạt sau tinh chỉnh).
4. **Hạn chế vận hành chấp nhận:** không WM (FIT bằng xdotool); chroot không
   bind `/dev/video*` (Venus `request_firmware` treo ~145 s); omnibox chỉ có ở
   chế độ `window`; `MediaDecoder` không giải mã video (ffmpeg tắt, đúng Q5);
   không flash trong Phase 0.
5. **Giao diện điện thoại (2026-12-19 17:07 UTC+7) — dùng thành phần OS, không
   tự thiết kế:** chốt kiến trúc `nova-phone` + `nova-touch` dùng chung
   `nova-kb.c` (bàn phím + Telex + clipboard), `nova-status.c`,
   `nova-home-indicator.c`, `nova-gesture.c`, `nova-scroll.c`, theme/font OS
   (`/opt/state/theme`, `font_scale`, `kb_vi`, `/usr/share/fonts`). Bỏ hẳn
   `matchbox-keyboard`/`keyboard.xml` và cử chỉ/OSK tự viết. Hiện/ẩn bàn phím
   theo tín hiệu focus của Firefox (`_MB_IM_INVOKER_COMMAND` qua
   `GTK_IM_MODULE=matchbox-im-invoker`), Firefox co giãn 1080×2196 ↔ 1080×1404;
   gõ bằng XTest (pool keycode + Shift cho chữ hoa); cử chỉ OS ghi
   `/opt/state/after_app` rồi `run.stop` theo hợp đồng shell. Chấp nhận một
   ngón, chưa pinch, trang không có `touchstart`, mic cần helper trong chroot.
6. **Giao diện Firefox (port firefox-ios/Fenix sang Rust, 2026-12-19 ~21:10 UTC+7):**
   chốt UI điện thoại viết lại bằng **Rust** (`tools/firefox-rs`, package `firefox-ui`,
   staticlib `firefox_ui` + cầu C `native/ffx.c`) thay cho `nova-phone` (vẫn giữ
   `nova-touch`/`nova-gesture`/`nova-scroll` làm chạm/cử chỉ OS), đúng 5 ảnh Fenix
   (Home, Browser, menu sheet, Cài đặt, Thẻ) và đổi tên app thành **Firefox**. Điều
   khiển Gecko qua **Marionette** (`--marionette -remote-allow-system-access`, cổng
   2828, `Marionette:SetContext chrome`; ẩn chrome desktop bằng `userChrome.css`,
   Firefox `(0,228) 1080×1812` ↔ `1080×1248` khi bàn phím OS hiện). Vẫn dùng thành
   phần OS: `nova-kb.c` (bàn phím/Telex/clipboard/mic), `nova-status.c`,
   `nova-home-indicator.c`, theme/font OS. Dấu trang/Lịch sử là **màn Rust native**
   truy vấn Places qua `WebDriver:ExecuteAsyncScript` (vì Firefox ESR desktop không có
   `about:bookmarks`/`about:history`, sidebar chrome không render trong tab); Tải
   xuống/Mật khẩu mở `about:downloads`/`about:logins`. Đăng nhập/Đồng bộ/đặt mặc định
   và thẻ Riêng tư/Đồng bộ chỉ toast. Tên trong danh sách shell đổi sau lần khởi động
   shell kế tiếp (không giết `nova-shell`). Chưa flash, chưa commit/push.


7. **Package Firefox chính thức của Mozilla (2026-12-20 07:25 UTC+7):** đổi id/package
   app Firefox thành **`org.mozilla.firefox`** (thư mục `/opt/apps/org.mozilla.firefox`)
   theo yêu cầu người dùng; giữ `app.conf` (`NAME=Firefox`, `EXEC=run.sh`, `ICON=F`,
   `VERSION=0.0.1`), `run.sh` và `assets/icon.rgba`; state lưới `home_layout`/
   `home_order` và `files_recent` chuyển theo id mới; đường dẫn nội bộ
   `/opt/state/novabrowser-gecko` (harness, profile, `firefox-ui`, `nova-touch`) giữ
   nguyên. Shell đang chạy cập nhật danh sách qua `shell_scan_apps()` ở handoff sau
   khi app thoát (không giết `nova-shell`). Chưa flash, chưa commit/push.



8. **Firefox trên Nova Native Userspace không Alpine (2026-12-20):** chọn viết lại launcher
   thành **ELF tĩnh Rust `aarch64-unknown-linux-musl`** (`tools/firefox-harness-rs`, bin
   `nova-firefox`, không phụ thuộc `/bin/sh`/BusyBox/mount/chroot của host) và giữ nguyên toàn
   bộ runtime Gecko/Xorg/UI trong rootfs `/opt/geckoroot` chạy qua `chroot(2)` — không port
   Gecko sang musl/nguồn khác ở bước này (đúng ghi chú của `docs/ALPINE_INDEPENDENCE_AUDIT.md`:
   port Gecko là hạng mục riêng). Launcher làm mount/umount2/chroot/mkdir/symlink/chmod/mkfifo,
   sinh `xorg.conf` (trùng byte với shell), chạy Xorg/Xvfb/weston + xrandr, spawn
   `nova-touch`/`firefox-ui`/`firefox-esr`, watcher xdotool, helper Phase 0 và cleanup như
   `harness.sh`. Cài bằng `tools/firefox-harness-rs/deploy.sh`: `$BASE/nova-firefox` +
   `app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox` (shell `execl()` thẳng ELF; chạy
   được cả trên ảnh Alpine cũ vì `/opt` dùng chung). Logic thuần tách `src/core.rs` có 7 unit
   test; `xorg.conf` diff 0 dòng với `write_xorg_conf`; ELF tĩnh 489.632 B không interpreter. Ảnh native 09:04 thêm `/bin/sh` (dash) nhưng vẫn thiếu
   mount/chroot/ps/date/xrandr/xdotool nên harness.sh vẫn không chạy — harness Rust không cần
   các lệnh đó. Chưa flash, chưa commit/push.
