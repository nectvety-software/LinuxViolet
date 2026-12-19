# Lộ trình trình duyệt theo mã nguồn mở Firefox (Gecko fork) cho NovaLinux — NovaBrowser

> **Quyết định phạm vi (2026-12-19):** người dùng chọn **Fork Gecko/Firefox**.
> Tài liệu này **thay thế** `docs/NOVABROWSER_ROADMAP.md` (phương án trình
> duyệt Rust sạch, không Firefox/Gecko — được giữ lại làm phương án thay thế).
> Ràng buộc còn hiệu lực: **không dùng Chromium/Blink/V8**. Ràng buộc cũ
> “không dùng/fork Firefox/Gecko” **đã bỏ**. Tài liệu là kiến trúc/lộ trình
> (chưa phải code); mỗi phiên chỉ làm một phase, qua Exit Gate mới đi tiếp.

## 0. Hệ quả của việc chọn Fork Gecko/Firefox (đọc trước)

1. **Ngôn ngữ/kho mã thay đổi:** Firefox/Gecko là mã nguồn **C++ + Rust + JS**
   (~30 triệu dòng, giấy phép MPL-2.0), build bằng `mach`/clang — **không còn
   là workspace Cargo thuần Rust** như lộ trình cũ. Phần Rust của Firefox
   (WebRender, Stylo, …) là một phần của cây Gecko; sản phẩm là bản fork
   Firefox, không phải app Rust nhúng engine.
2. **Toàn bộ tầng web có sẵn của Firefox**: Necko (HTTP/1.1, HTTP/2, HTTP/3,
   TLS/NSS, DNS), SpiderMonkey (JS), Gecko DOM/CSS/layout, WebRender, e10s
   content process + sandbox Linux, Enhanced Tracking Protection, Reader Mode,
   download manager, profile/session, add-ons. `novabrowser-net/tab/gpu` của
   lộ trình cũ **không còn cần viết mới**.
3. **Mozilla không cho dùng thương hiệu Firefox cho bản sửa đổi:** tên hiển
   thị/icon phải là **NovaBrowser** (logo/icon tự tạo hoặc giấy phép rõ ràng);
   tuân thủ MPL-2.0: công khai mã nguồn + patch, giữ thông báo bản quyền,
   không dùng chữ/logo “Firefox”.
4. **Việc mới lớn nhất không nằm ở Gecko mà ở tầng hiển thị:** NovaLinux
   hiện **không có X11, Wayland hay compositor** — mỗi app tự vẽ DRM/KMS
   fullscreen bằng `nova-ui` CPU. Firefox Linux cần display server (X11/Wayland
   + GTK3/4). Phải làm **display bridge** và chứng minh nó chạy được **trước**
   khi đầu tư fork/branding.
5. **Không có GPU userspace:** rootfs không có Mesa/DRI/GLES/Vulkan (Adreno 612
   chỉ có kgsl) → Gecko phải render **CPU/software WebRender (SWGL)**; hiệu
   năng trang hiện đại sẽ thấp — phải đo thật ở Phase 0 và đặt kỳ vọng đúng.
6. **Hợp nhất tự nhiên với NovaLinux:** rootfs là **Alpine 3.25 aarch64
   (musl)**; `/opt` là ext4 106 GB bền; đã có tiền lệ `/opt/chromeroot`
   (Alpine chroot cho Chromium). Vì vậy con đường ngắn nhất là **Alpine
   `firefox`/`firefox-esr` + deps trong `/opt/geckoroot`**, và nguồn build
   source tham chiếu là **Alpine aports** (cùng musl/aarch64) thay vì tự dựng
   cross-toolchain từ đầu.
7. **Sandbox của Firefox phụ thuộc kernel:** Linux content sandbox dùng
   seccomp-bpf + user namespace; kernel violet 4.14 chưa rõ cấu hình này
   (`kernel/novalinux.config` chỉ là fragment 29 dòng) → Phase 2 phải probe;
   nếu không đủ, chạy reduced sandbox và ghi rõ nợ bảo mật.
8. **Đồng hồ:** RTC violet chạy từ 1970 tới khi NTP (`time-sync`); TLS của
   Firefox sẽ lỗi chứng chỉ nếu giờ sai — kiểm tra trước mọi phép thử HTTPS.
9. **Giấy phép/codec:** MPL-2.0 (Firefox), fontconfig/font OFL (Roboto/Noto),
   H.264/AAC phụ thuộc ffmpeg hệ thống (LGPL/GPL — phải chốt), DRM/Widevine
   không hỗ trợ. Ghi sổ `docs/third-party-licenses.md`.

## 1. Thực tế thiết bị/rootfs & lựa chọn kiến trúc

| Yếu tố | Hiện trạng trong repo | Hệ quả cho Gecko fork |
|---|---|---|
| Rootfs | Alpine 3.25 aarch64, **musl**, initramfs RAM; overlay `rootfs-overlay/` | Binary Firefox musl (Alpine aports) khớp libc; cài vào `/opt/geckoroot` (bền) thay vì nhét vào initramfs |
| Lưu trữ | `/opt` ext4 106 GB rw; `/opt/chromeroot` đã dùng cho Chromium | `/opt/geckoroot` = chroot/prefix cho Firefox + thư viện GTK/NSS/ICU/fontconfig; profile/download ở `/opt/state` |
| Hiển thị | Không compositor/WM; app tự mở DRM/KMS fullscreen 1080×2340 bằng `nova-ui`; kernel có `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_FB=y` | Cần **display bridge** (Xorg fbdev hoặc Wayland compositor phần mềm) + handoff với shell (`after_app`, `SIGSTOP`) |
| GPU | kgsl có, rootfs **không có** Mesa/DRI/GLES/Vulkan | Firefox dùng WebRender software (SWGL)/CPU compositing; không tăng tốc GPU |
| CPU/RAM | Snapdragon 675 8 nhân, 6 GB RAM | Giới hạn content process (`dom.ipc.processCount`), tắt telemetry/Pocket/updater; đo RSS/tốc độ thật |
| Kernel | 4.14 downstream, config đầy đủ ngoài repo | Phase 2 probe seccomp/userns/memfd; có thể phải chạy sandbox giảm |
| Build | WSL + `aarch64-linux-gnu-gcc-12`; host rustc/cargo; chưa có clang/llvm/node/nasm kiểm kê | Build Firefox cần clang/lld (hoặc GCC), Rust, node, Python, nasm, 15–30 GB đĩa, nhiều giờ; dùng aports + container/qemu hoặc cross clang; Phase 0 khảo sát trước |
| Font/tiếng Việt | Shell dùng Roboto nhúng; Alpine có fontconfig/freetype/harfbuzz | Gecko dùng fontconfig → cài Roboto/Noto OFL vào `/opt/geckoroot` + manifest giấy phép; cấm font pixel |
| Debug/SSH | `tools/ssh-exec.py`, `/opt/state/debug/cmd`, `frame.ppm` | Dùng cùng quy trình kiểm chứng: chụp màn hình, đọc `/proc/<pid>/status`, `ps`, log |

### 1.1. Ba mức “fork” (chốt dần ở Phase 0/1)

| Mức | Nội dung | Ưu / nhược | Đề xuất |
|---|---|---|---|
| **L1 — Package-fork** | Dùng bản Firefox (ESR) của Alpine aarch64 trong `/opt/geckoroot` + bộ `policies.json`, `autoconfig`, `user.js`, branding/tên/icon riêng, patch UI tối thiểu (`omni.ja`? hạn chế) | Nhanh, ít rủi ro, có browser chạy ngay để đo; chưa phải build từ source | **Bắt buộc ở Phase 0** (để chứng minh display + hiệu năng); là sản phẩm dự phòng nếu build source bất khả thi |
| **L2 — Source fork** | Fetch nguồn Firefox ESR (tag ghim + sha256) + patch queue (branding, prefs mặc định, tắt telemetry/updater/crashreporter, đường tải xuống, trang chủ, bỏ Pocket/ads, tối ưu) build theo aports/mozconfig ra binary NovaBrowser | Đúng nghĩa “fork mã nguồn mở Firefox”; kiểm soát sâu; build nặng, phải sync ESR định kỳ | **Mục tiêu Phase 1** nếu khảo sát build khả thi; nếu không, ghi ADR và ở L1 có kiểm soát |
| **L3 — Deep fork UI** | Viết lại chrome/UI Firefox (XUL/WebExt/GTK widget) hoặc làm widget backend Gecko riêng kiểu Gonk (không X11/Wayland) | Rất lớn, gãy mỗi lần lên ESR; không khuyến nghị | Không làm trong 4 phase này |

> Không commit mã nguồn Firefox vào repo: repo chỉ chứa **patch queue +
> script fetch theo tag/sha256 + branding/policies**; tarball nguồn giữ ở máy
> build/artifact theo MPL-2.0 (công khai kèm bản phát hành).

### 1.2. Display bridge — các ứng viên thử ở Phase 0

| Ứng viên | Ý tưởng | Điểm cần kiểm | Rủi ro |
|---|---|---|---|
| **A. Xorg + fbdev + libinput** | `xorg-server` + `xf86-video-fbdev` trên `/dev/fb0` (fbdev emulation của DRM) + `xf86-input-libinput` cho touch; Firefox chạy X11 (`MOZ_ENABLE_WAYLAND=0`) | Xorg mở được `/dev/fb0` 1080×2340; touch evdev → X pointer; vẽ phần mềm; phối hợp DRM master với shell | Xorg fbdev có thể không hỗ trợ page-flip/tốc độ; cần tắt shell giữ DRM trước khi X chạy |
| **B. Wayland compositor tối giản** | Weston `--use-pixman` (nếu GBM chấp nhận không có DRI driver) hoặc compositor Rust (Smithay/custom) chỉ `wl_shm` + DRM dumb buffer + evdev | Gecko/GTK Wayland có render được với `wl_shm`/không EGL không; input/OSK | Cửa sổ/EGL: nhiều toolkit Wayland đòi EGL; effort viết compositor lớn |
| **C. Widget backend Gecko riêng (Gonk-like)** | Thay `widget/gtk` bằng backend DRM/KMS + evdev + software compositor | Khối lượng mã cực lớn, bám sát nội bộ Gecko | **Không làm** trừ khi A và B đều thất bại; khi đó dừng và báo cáo |

**Thứ tự thử Phase 0:** A → B (weston pixman) → nếu cần, dựng compositor `wl_shm`
tối giản → C chỉ là phương án cuối, cần quyết định riêng của người dùng.

### 1.3. Kiến trúc mục tiêu

```
┌────────────────────────────────────────────────────────────────────┐
│ Nova shell (DRM/KMS fullscreen, evdev, Home Indicator, nova-ui)    │
│   launch / after_app / SIGSTOP  ◄──►  bridge launcher              │
└──────────────────────────────┬─────────────────────────────────────┘
                               │ bàn giao DRM + khởi động bridge
┌──────────────────────────────▼─────────────────────────────────────┐
│ Display bridge (CPU, không GPU)                                    │
│   A: Xorg + fbdev + libinput (X11)                                 │
│   B: compositor Wayland tối giản (wl_shm + DRM dumb buffer)       │
│   + inject touch/key (OSK nova-kb → XTest/uinput/virtual-keyboard) │
└──────────────────────────────┬─────────────────────────────────────┘
                               │ X11 / Wayland protocol
┌──────────────────────────────▼─────────────────────────────────────┐
│ NovaBrowser = Firefox/Gecko fork (MPL-2.0)                         │
│  parent/browser process: GTK chrome, Necko (HTTP1/2/3, NSS, DNS),  │
│    policies/ETP, download manager, profile, permissions            │
│  content process(es) e10s: DOM/CSS, SpiderMonkey, WebRender SWGL  │
│  media: codec builtin (Opus/Vorbis/VP8/VP9/AV1); H.264/AAC theo Q5 │
│  profile: /opt/state/novabrowser/profile   downloads: /opt/state/… │
└──────────────────────────────┬─────────────────────────────────────┘
                               │ chroot/prefix
┌──────────────────────────────▼─────────────────────────────────────┐
│ /opt/geckoroot: Firefox binary + GTK3/NSS/ICU/fontconfig/fonts OFL │
│ /opt/state/novabrowser: profile, downloads, policies đã áp         │
└────────────────────────────────────────────────────────────────────┘
```

## 2. Tổng quan 4 phase (Gecko fork)

| Phase | Tên | Mục tiêu | Chạm tới | Exit Gate (tóm tắt) |
|---|---|---|---|---|
| **0** | Feasibility & Display Bridge | Chứng minh Gecko (Firefox Alpine aarch64) chạy được trên violet với display bridge + touch + bàn phím ảo; đo hiệu năng; khảo sát build source; chốt mức fork & backend hiển thị | `/opt/geckoroot`, `tools/display-bridge/`, `docs/gecko-phase0-report.md`, `docs/gecko-decisions.md` | Firefox mở được `https://example.com` + trang tiếng Việt hiển thị trên màn 1080×2340; cuộn bằng chạm; gõ URL bằng bàn phím ảo; có bảng đo (khởi động, mở trang, RSS, CPU); không sửa shell/browser-rs; chưa flash |
| **1** | Gecko fork build pipeline & NovaBrowser | Fork nguồn Firefox ESR theo aports + patch queue + branding/policies; build lặp lại được; thay bản package bằng NovaBrowser | `tools/gecko/` (`patches/`, `branding/`, `policies/`, `prefs/`, `mozconfig/`, `scripts/`), `/opt/geckoroot` | `scripts/build.sh` sinh NovaBrowser từ nguồn (hoặc ADR chốt L1 nếu bất khả thi); chạy trên máy; tên/icon riêng (không thương hiệu Firefox); telemetry/updater tắt; sha256 + giấy phép MPL/NOTICE; không chậm hơn baseline Phase 0 quá 15% |
| **2** | Tích hợp OS, input & bảo mật | Tile/builtin shell + handoff Home/Recents/đổi app; bàn phím OS Telex + clipboard; safe area; download manager; font tiếng Việt + giấy phép; Reader/Offline; ETP/mixed content; probe & bật sandbox content process nếu kernel cho | `tools/display-bridge/`, `tools/gecko/`, `tools/shell/shell_core.c` (`job_aware`/builtin), `tools/shell/shell_icons.c`, `rootfs-overlay/usr/bin/…`, `build/make_rootfs.sh`, `docs/third-party-licenses.md` | Mở từ tile shell; Home/Recents/vuốt ngang hoạt động; gõ tiếng Việt qua bàn phím OS trong omnibox/form; tải file vào Downloads; trang offline mở khi tắt mạng; fixture mixed content/tracker bị chặn; báo cáo sandbox (bật/giới hạn); soak 30 phút |
| **3** | Tối ưu, quy trình bảo mật & phát hành | Tinh chỉnh RAM/CPU/pin; quy trình sync ESR + vá bảo mật; quyết định thay `nova-browser` (Chromium) hay giữ fallback; đưa vào rootfs; flash khi có xác nhận | `tools/gecko/scripts/sync-esr.sh`, prefs tối ưu, `build/make_rootfs.sh`, `build/build_boot.sh`, `build/make_recovery.sh`, tài liệu người dùng | Benchmark trước/sau; soak 2 h + đo pin; diễn tập vá ESR (sync → rebase patch → build → verify); quyết định cutover + rollback có kiểm chứng; chỉ flash khi người dùng xác nhận |

## 3. Chi tiết từng phase

### Phase 0 — Feasibility & Display Bridge (chưa build source)

**Mục tiêu**

- Chứng minh trên máy thật: Gecko (bản Alpine `firefox`/`firefox-esr` aarch64
  trong `/opt/geckoroot`) hiển thị được qua display bridge, nhận touch và
  bàn phím ảo, tải được trang HTTPS; đo hiệu năng/RAM/CPU thực tế.
- Khảo sát nguồn build: aports/mozconfig, tài nguyên host (đĩa, RAM, CPU,
  clang/rust/node/nasm), thử chuẩn bị recipe — **chưa cần build xong**.
- Chốt trong `docs/gecko-decisions.md`: mức fork (L1/L2/L3), display backend
  (A/B/C), kênh Firefox (ESR mới nhất khả dụng), phạm vi UI, codec.

**Việc cần làm (thứ tự)**

1. **Khảo sát gói Alpine** (từ WSL/PC hoặc trên máy): APKINDEX
   `latest-stable/aarch64` cho `firefox`/`firefox-esr` và phụ thuộc (GTK3,
   NSS, ICU, fontconfig, harfbuzz, freetype, ffmpeg-libs…); ước tính dung
   lượng giải nén (thường 300–600 MB) và dung lượng `/opt` còn trống.
2. **Dựng `/opt/geckoroot`** (trên máy, giống `chromeroot` nhưng độc lập):
   tải apk + giải nén (hoặc dùng `apk` nếu có trong rootfs), mount
   `/proc /sys /dev /dev/pts /dev/shm` + copy `resolv.conf`, cài font OFL
   Roboto/Noto tiếng Việt + `fonts.conf`, cấu hình `$HOME`/profile trong
   `/opt/state/novabrowser-gecko/`.
3. **Display bridge — thử A trước**:
   - Cài `xorg-server`, `xf86-video-fbdev`, `xf86-input-libinput` (và
     `xorg-xinit`/`xterm` nhỏ để test) vào `geckoroot`; xorg.conf dùng
     `/dev/fb0` 1080×2340, input evdev touch.
   - Bảo đảm shell nhả DRM trước khi Xorg chạy (dùng quy trình handoff đã
     kiểm chứng với `nova-browser`/`nova-ai`: `shell launch` → app ghi
     `after_app` + `SIGSTOP`; ở Phase 0 có thể test bằng cách thêm app
     `/opt/apps/novabrowser/app.conf` trỏ tới script bridge).
   - Chụp `/opt/state/debug/frame.ppm` hoặc so pixel màn hình; xác nhận cửa
     sổ GTK test (ví dụ `zenity`/`gtk3-demo` tối giản) hiện 1080×2340.
   - Nếu A không lên: thử **B** (`weston --use-pixman`; nếu thiếu EGL/GBM thì
     dựng compositor tối giản `wl_shm` + DRM dumb buffer bằng Rust trong
     `tools/display-bridge/wayland/`); ghi log lỗi nguyên văn.
4. **Chạy Firefox trong `geckoroot`**:
   - `MOZ_ENABLE_WAYLAND=0` (với X11), profile riêng `--no-remote --profile`;
     tắt sandbox tạm nếu kernel chưa hỗ trợ (`MOZ_DISABLE_CONTENT_SANDBOX=1`
     cho phép thử, ghi rõ đây chỉ là bước đo Phase 0).
   - Ép render phần mềm nếu cần (`gfx.webrender.software=true`,
     `LIBGL_ALWAYS_SOFTWARE=1`, `MOZ_X11_EGL=0` — ghi tổ hợp nào chạy).
   - Mở `https://example.com`, `https://vi.wikipedia.org`, một trang tin
     tiếng Việt; chụp màn hình (PPM) làm bằng chứng.
5. **Bàn phím ảo & input**: `nova-kb` của OS vẽ trên màn hình chính hay X?
   Ở Phase 0 chứng minh đường gõ chữ: (a) bridge nhận sự kiện từ `uinput`
   (kernel có `CONFIG_UHID=y`, kiểm thêm `CONFIG_INPUT_UINPUT`), hoặc
   (b) dùng `xdotool`/XTest từ một app bàn phím tối giản. Gate: gõ được URL
   vào omnibox Firefox bằng đường bàn phím ảo (chưa cần Telex; Telex phase 2).
6. **Đo hiệu năng** (ghi số thật, kèm cách đo):
   - thời gian từ lúc chạy tiến trình đến cửa sổ Firefox hiện; thời gian mở
     `example.com`/trang wiki tới khi hiện nội dung;
   - tổng RSS (cộng mọi tiến trình `firefox`/`firefox-bin`/content) lúc rảnh
     và sau khi tải trang; CPU % 5 s rảnh;
   - cuộn trang (so hash vùng nội dung trước/sau + độ trễ cảm nhận);
   - thử `dom.ipc.processCount=1` + tắt telemetry/Pocket/updater (prefs tạm).
7. **Khảo sát build source**: đọc APKBUILD `community/firefox*` (hoặc
   tarball nguồn ESR), kiểm host: `clang --version`, `lld`, `node`, `nasm`,
   `python3`, dung lượng đĩa trống, RAM; ghi thời gian ước tính và đường build
   (container/qemu aarch64, cross clang, hay nhờ CI). Nếu có thể, thử
   `./mach configure` với `mozconfig` khung — chưa cần build hết.

**Không làm ở Phase 0:** không build Firefox từ nguồn, không viết patch/branding,
không sửa `tools/browser-rs`, `tools/shell*`, `build/make_rootfs.sh`,
không flash, không commit/push (chỉ hot-swap trong `/opt` và `/opt/apps`).

**Rủi ro dễ gãy & cách chống**

| Rủi ro | Dấu hiệu | Cách chống |
|---|---|---|
| Không có display server chạy được | Xorg `(EE) no screens found` / weston thiếu GBM/EGL; màn đen | Thử lần lượt A → B; lưu log Xorg/weston; thử `fbdev` `/dev/fb0` trực tiếp; nếu cả A/B thất bại → dừng, báo cáo + đề xuất C kèm ước lượng lớn |
| Shell giữ DRM | Firefox/X không mở được `/dev/dri` hoặc `/dev/fb0` | Dùng đúng luồng handoff của shell (app.conf + `after_app` + `SIGSTOP`); test thủ công bằng dừng shell cẩn thận và ghi lại cách khôi phục; **không kill shell bừa** |
| Thiếu gói Alpine aarch64 | APKINDEX không có firefox/không đủ deps | Kiểm tra repo community; nếu thiếu gói → thử build source (chuyển nhanh sang khảo sát L2) hoặc dùng rootfs glibc? (không có); ghi rõ |
| Firefox thiếu lib/GL khi chạy musl | `Error while loading shared libraries` / crash EGL | `ldd` trong chroot; cài đủ deps; dùng software rendering; `MOZ_LOG`/`--debug` |
| RAM cạn/OOM | kernel kill content process; tổng RSS > 1,5 GB | `dom.ipc.processCount=1`, tắt telemetry/Pocket/updater, giới hạn cache; đo từng bước; ghi kết quả |
| Chữ tiếng Việt lỗi font | ô vuông/dấu rời | Cài fontconfig + Roboto/Noto OFL, `fc-cache`, `fc-list :lang=vi`; test “Tiếng Việt, ệ, ữ, ợ”; **không font pixel** |
| RTC 1970 → TLS fail | `SEC_ERROR_...`/`certificate not yet valid` | Chạy `time-sync`/NTP trước khi test; ghi rõ giờ máy trong báo cáo; không bỏ qua xác thực chứng chỉ |
| Bàn phím ảo không gõ được | Không nhập được URL | Thử `uinput` (kiểm `/dev/uinput`) hoặc XTest; ghi đường nào chạy; nếu cả hai không → blocker, báo cáo |
| Toàn bộ file apk/nguồn nằm ngoài repo | Mất sau rebuild | Lưu URL + sha256 + script tải lại trong `tools/display-bridge/`/`tools/gecko/`; ghi `source.lock` ngay từ Phase 0 |
| Thời gian/đĩa build source không đủ | `mach` hết đĩa/OOM khi link | Khảo sát trước ở bước 7; nếu không đủ, ADR chọn L1 + ghi rõ điều kiện nâng lên L2 |

**Tiêu chí nghiệm thu (Exit Gate)**

1. **Hiển thị**: Firefox trong `/opt/geckoroot` mở cửa sổ fullscreen 1080×2340
   trên violet qua display bridge (A hoặc B, ghi rõ lệnh); ảnh PPM chứng minh
   trang `https://example.com` và một trang tiếng Việt hiển thị đúng chữ có
   dấu + ảnh.
2. **Input**: cuộn trang bằng chạm (hash vùng nội dung đổi); gõ được URL vào
   omnibox bằng đường bàn phím ảo → điều hướng thành công.
3. **TLS/giờ**: HTTPS xác thực đúng (giờ đã NTP), không dùng cờ bỏ qua chứng
   chỉ; ghi rõ nếu có lỗi chứng chỉ do giờ.
4. **Số đo** (bảng trong báo cáo, đo ≥ 2 lần): thời gian khởi động, mở
   `example.com`, mở vi.wikipedia; tổng RSS (rảnh / sau tải trang); CPU 5 s
   rảnh; kết quả cuộn; phiên bản Firefox + sha256 các gói apk. Nếu vượt ngân
   sách đề xuất (khởi động ≤ 8 s, mở example.com ≤ 6 s, RSS ≤ 600 MB với 1
   content process) thì ghi rõ mức vượt và nguyên nhân/tinh chỉnh đã thử.
5. **Khảo sát source**: `docs/gecko-phase0-report.md` có phần build feasibility
   (a) APKBUILD/nguồn nào, (b) tài nguyên host, (c) ước tính thời gian/đĩa,
   (d) chốt L1/L2, backend hiển thị, ESR, UI scope, codec trong
   `docs/gecko-decisions.md` kèm chữ ký ngày.
6. **Không phá hiện trạng**: `git status` không sửa `tools/browser-rs`,
   `tools/shell*`, `build/make_rootfs.sh`; shell vẫn chạy được sau khi thoát
   Firefox; `/opt/chromeroot` + `nova-browser` còn nguyên; không flash.
7. **Tài liệu**: báo cáo + quyết định + `CHANGELOG.md` + daily + memory.

### Phase 1 — Gecko fork build pipeline & NovaBrowser

**Mục tiêu**

- Xây dựng quy trình build lặp lại được cho **NovaBrowser** từ mã nguồn
  Firefox ESR (mức L2) theo recipe Alpine aports (hoặc ghi ADR nếu chuyển
  L1): fetch theo tag + sha256, patch queue nằm trong repo, branding riêng
  (tên/icon/logo **không** dùng thương hiệu Firefox), policies/prefs mặc định,
  tắt telemetry/updater/crashreporter/Pocket/ads, đường tải xuống và trang chủ
  Nova, cài vào `/opt/geckoroot`, ghi sha256.
- Giữ nguyên display bridge đã chọn ở Phase 0; chứng minh NovaBrowser thay
  được bản package mà không hồi quy hiệu năng quá 15% so với baseline.

**Chạm tới:** `tools/gecko/` (mới: `source.lock`, `mozconfig/`, `patches/`,
`branding/`, `policies/`, `prefs/`, `scripts/{fetch-source,build,package,
deploy-test,sync-esr}.sh`), `/opt/geckoroot`, `docs/gecko-phase1-report.md`.

**Việc cần làm**

1. `source.lock`: chọn Firefox **ESR** (bản mới nhất có trong Alpine aports
   hoặc mozilla-esr tarball), URL + sha256; script `fetch-source.sh` tải +
   giải nén vào thư mục build ngoài repo (`/root/build/firefox-src`).
2. `mozconfig/aarch64-musl-release`: khung theo APKBUILD Alpine (`--enable-
   application=browser`, `--enable-release`, `--enable-optimize`, branding
   `browser/branding/novabrowser`, tắt tests/crashreporter/updater, toolkit
   GTK3 theo bridge A/B, sysroot musl/aarch64). **Xác minh từng cờ với thực
   tế aports**, ghi cờ nào đã đổi.
3. `patches/`: patch queue nhỏ, có `series` + mô tả từng patch: branding
   (app name, `application.ini`, version display), prefs mặc định
   (`browser/default/preferences` hoặc `policies.json` + `autoconfig` nếu đủ),
   download dir `/opt/state/novabrowser/downloads`, trang chủ, tắt
   telemetry/studies/updater/Pocket/ads, bỏ hoặc ẩn các mục không dùng.
4. `branding/`: tên **NovaBrowser**, icon 256/512 px tự tạo (không vẽ lại logo
   Firefox), màu accent theo OS; lưu nguồn giấy phép ảnh.
5. `scripts/build.sh`: build trong container/VM aarch64 hoặc cross toolchain
   đã chốt; log thời gian, đĩa, phiên bản clang/rust/node; output binary +
   `omni.ja`/resources; `scripts/package-geckoroot.sh` cập nhật `/opt/geckoroot`
   theo kiểu atomic (thư mục tạm + rename) + ghi `SHA256SUMS`.
6. Kiểm tra trên máy: mở trang như Phase 0, `about:buildconfig`/`about:support`
   cho thấy bản fork, telemetry/updater không gửi request (kiểm bằng log/prefs
   hoặc chặn mạng thử), tên/icon xuất hiện đúng ở tile/app/debug.
7. Tài liệu giấy phép: `docs/third-party-licenses.md` mục Firefox (MPL-2.0,
   nguồn + patch), GTK/NSS/ICU/fontconfig/fonts, codec; ghi rõ nghĩa vụ MPL.

**Rủi ro dễ gãy**

| Rủi ro | Cách chống |
|---|---|
| Build aarch64 musl thất bại (thiếu sysroot/clang/lld/mozjs) | Bám sát APKBUILD aports + container `alpine:3.25`; nếu cross không được → build trong QEMU aarch64 hoặc máy aarch64 thật; ghi log; nếu vẫn bất khả thi → ADR chuyển sang L1 (package + policy/branding) và vẫn đạt gate bằng L1 |
| Hết đĩa/RAM khi link | Không commit nguồn; build ở `/root/build`/ổ lớn; giới hạn `-j`; dọn object giữa chừng; báo trước dung lượng cần |
| Patch gãy khi lên ESR | Giữ patch nhỏ, tách theo mục đích, hạn chế sửa C++; ưu tiên `policies.json`/`autoconfig`/branding file thay vì patch mã; `sync-esr.sh` kiểm tra apply `--dry-run` |
| Vi phạm thương hiệu Mozilla | Không dùng chữ/logo Firefox, không đặt tên `firefox` trong tên hiển thị; giữ thông báo bản quyền MPL; ghi nguồn; tên gói/binary `novabrowser` (tên gói hệ thống có thể là `nova-gecko` nếu cần) |
| Chậm hơn bản package | Đo lại cùng bộ benchmark; nếu chậm > 15% → so cờ optimize/PGO/LTO; ghi kết quả |
| Nguồn không tải được trong môi trường | Cache tarball + sha256; ghi hướng dẫn tải thủ công |

**Tiêu chí nghiệm thu (Exit Gate)**

1. `tools/gecko/scripts/build.sh` chạy lặp lại được, log đầy đủ, sinh gói
   NovaBrowser phiên bản ESR ghim; sha256 ghi trong báo cáo. (Nếu chọn L1 theo
   ADR: `package-geckoroot.sh` + policies/branding/autoconfig áp từ repo, vẫn
   phải có script tái lập + sha256.)
2. Trên máy: NovaBrowser mở đủ 3 trang chuẩn (example.com, vi.wikipedia, trang
   tin) qua display bridge; tên/icon NovaBrowser (không phải Firefox) trong
   cửa sổ/settings/about; `about:support` ghi bản fork.
3. Telemetry/updater/crashreporter/Pocket tắt: không có request tới máy chủ
   Mozilla (chứng minh bằng log/chặn DNS trong thử nghiệm hoặc prefs).
4. Hiệu năng không hồi quy > 15% so với Phase 0 (khởi động, mở trang, RSS,
   CPU); cuộn trang dùng được.
5. Giấy phép: MPL-2.0 + NOTICE + danh sách thành phần trong
   `docs/third-party-licenses.md`; nguồn/patch công khai trong repo (không
   chứa nguồn Firefox).
6. Hồi quy Phase 0 vẫn đạt; shell/`nova-browser` cũ không bị ảnh hưởng.

### Phase 2 — Tích hợp OS, input, storage & bảo mật

**Mục tiêu**

- Đưa NovaBrowser thành app hệ thống giống `nova-browser`: đăng ký tile/app
  (`/opt/apps/novabrowser/` hoặc builtin), `job_aware("/usr/bin/novabrowser")`
  + `NOVA_SHELL_JOB` để Home/Recents/vuốt ngang hoạt động; display bridge
  khởi động/đóng cùng vòng đời app và trả DRM cho shell sạch sẽ.
- Bàn phím OS tiếng Việt (Telex) gõ được trong omnibox/form; clipboard hai
  chiều; safe area/Home Indicator; cử chỉ quay lại/cuộn.
- Download manager (Firefox) trỏ `/opt/state/novabrowser/downloads` (hoặc thư
  mục chung của OS), hiện tiến trình, mở file bằng app hệ thống.
- Font hệ thống + font OFL tiếng Việt + `docs/third-party-licenses.md`.
- Reader Mode (có sẵn) + Offline (Work Offline/Reader cache/chứng minh mở lại
  không mạng); ETP chặt + chặn mixed content + HTTPS-only; profile 0700,
  permissions; probe & bật sandbox content process e10s nếu kernel cho.
- Media: chính sách codec chốt ở Q5 (builtin Opus/Vorbis/VP8/VP9/AV1; thêm
  H.264/AAC qua ffmpeg hay không; DRM/Widevine: không).

**Chạm tới:** `tools/display-bridge/`, `tools/gecko/` (prefs/policies mới),
`tools/shell/shell_core.c` (job_aware/builtin, thay đổi tối thiểu),
`tools/shell/shell_icons.c` (icon `novabrowser`), `rootfs-overlay/usr/bin/
novabrowser` (script/launcher), `rootfs-overlay/init` (nếu cần),
`build/make_rootfs.sh` (chỉ khi chốt đóng gói), `tools/ui-kit/nova-kb.*`
(dùng, không sửa nếu không cần), `docs/third-party-licenses.md`.

**Rủi ro dễ gãy**

| Rủi ro | Cách chống |
|---|---|
| Bridge giữ DRM, shell trắng/mất master | Bridge là foreground duy nhất; đóng fd DRM khi spawn content process (Firefox không cần DRM fd nhưng bridge thì có); app thoát phải trả quyền; test lặp mở/đóng 10 lần |
| Sửa `shell_core.c` ảnh hưởng app khác | Chỉ thêm `/usr/bin/novabrowser` vào `job_aware` + nhánh builtin; giữ tương thích; test lại `nova-browser`, `nova-ai`; build shell bằng zig; nếu rủi ro → để app tự xử lý Home không cần job_aware |
| Bàn phím OSK vẽ DRM đè lên X/Wayland | Phase 0 đã chọn đường gõ (uinput/XTest); Phase 2 tích hợp `nova-kb` vẽ ở lớp trên cùng hoặc dùng OSK trong bridge; test Telex tiếng Việt |
| Sandbox không bật được trên kernel 4.14 | Probe seccomp/userns; ghi báo cáo “bật/giảm/tắt” + lý do; nếu tắt, giới hạn bằng bridge/OS (không chạy tab song song lạ?) và ghi nợ bảo mật |
| Profile/cookie/Firefox lưu bừa vào RAM | Đặt `--profile` / `HOME` vào `/opt/state/novabrowser/profile` (0700); dọn cache khi giới hạn; không để trong `/root` không kiểm soát |
| Codec giấy phép | Mặc định chỉ codec mở builtin; H.264/AAC chỉ thêm khi chốt Q5 và ghi giấy phép; không Widevine |
| Offline/Reader không hoạt động khi tắt mạng | Test bằng tắt Wi-Fi hoặc chặn DNS; ghi cách làm + giới hạn |

**Tiêu chí nghiệm thu (Exit Gate)**

1. Mở từ tile/builtin shell; Home/Recents/vuốt ngang đổi app hoạt động; đóng
   app shell hiện lại không lỗi DRM; Home Indicator + safe area không đè
   toolbar/nội dung.
2. Telex/nova-kb gõ tiếng Việt trong omnibox và một form; clipboard copy từ
   trang → dán vào app khác (và ngược lại).
3. Tải file → nằm trong thư mục Downloads đã chốt; hiện/ dọn tiến trình; mở
   bằng app hệ thống.
4. Font tiếng Việt hiển thị đúng (ảnh PPM), `docs/third-party-licenses.md` đủ
   cho font + thành phần Firefox/Gecko; không font pixel.
5. Reader Mode trích nội dung đúng; lưu trang offline → tắt mạng → mở lại đủ
   chữ/ảnh.
6. ETP chặt bật mặc định; fixture tracker và mixed content bị chặn (có đếm/lý
   do); HTTPS-only; cảnh báo chứng chỉ không bypass.
7. Báo cáo sandbox: kết quả probe kernel + chế độ e10s thực tế (process count,
   seccomp/userns bật hay giảm) kèm bằng chứng `ps`/log.
8. Soak 30 phút không crash, không rò tiến trình; RSS/pin ghi báo cáo; hồi
   quy Phase 0/1 đạt.

### Phase 3 — Tối ưu, quy trình bảo mật & phát hành

**Mục tiêu**

- Tinh chỉnh hiệu năng/RAM/pin cho NovaBrowser (prefs, process count, cache,
  tắt/tối ưu phần nặng, ưu tiên CPU); đặt benchmark chốt.
- Quy trình cập nhật bảo mật ESR: `sync-esr.sh` (đổi tag ESR → rebase patch →
  build → test gate nhanh → phát hành), theo dõi CVE Mozilla.
- Chốt cutover: NovaBrowser thay `nova-browser` (Chromium) hay giữ song song;
  kế hoạch rollback (giữ `/opt/chromeroot` + binary cũ ít nhất một vòng).
- Đưa vào rootfs/boot/recovery theo quy ước (chỉ khi có xác nhận người dùng
  mới flash; không đụng `userdata`; SHA-256 + read-back).
- Tài liệu người dùng + giới hạn đã biết.

**Chạm tới:** `tools/gecko/prefs/`, `tools/gecko/scripts/sync-esr.sh`,
`build/make_rootfs.sh` (nếu còn cần nhúng launcher), `build/build_boot.sh`,
`build/make_recovery.sh`, `docs/novabrowser.md`, `docs/third-party-licenses.md`.

**Rủi ro dễ gãy**

| Rủi ro | Cách chống |
|---|---|
| Tối ưu làm hỏng bảo mật (tắt sandbox/quá ít process) | Ghi rõ đánh đổi trong tài liệu; giữ ETP/HTTPS-only; đo pin/RAM trước-sau |
| Mất đồng bộ bảo mật với Firefox | Lịch sync ESR + patch nhỏ; diễn tập vá 1 bản; ghi “trạng thái bảo mật: dựa trên ESR x.y” |
| Flash lỗi làm mất máy | Không tự flash; xác nhận; chỉ boot/recovery; SHA-256 + đọc lại; giữ ảnh cũ để cứu |
| Hết dung lượng `/opt` khi cập nhật | Cập nhật atomic thư mục tạm + đổi tên; giữ 1 bản cũ; kiểm dung lượng trước |
| Rollback kẹt vì shell đã đổi | Cutover theo bước: giữ builtin `browser` trỏ cũ → đổi khi NovaBrowser ổn định 1 tuần; rollback chỉ cần đổi symlink/exec |

**Tiêu chí nghiệm thu (Exit Gate)**

1. Benchmark trước/sau (khởi động, mở 3 trang, RSS, CPU, pin %/30 phút,
   soak 2 h) có bảng so sánh với Phase 0/1/2.
2. `sync-esr.sh` chạy thử với một bản ESR vá (hoặc dry-run rebase) thành
   công; tài liệu quy trình phát hành + rollback.
3. Quyết định cutover được thực hiện + kiểm chứng: mở NovaBrowser từ tile
   shell; nếu giữ song song thì ghi rõ lý do; rollback thử thành công.
4. Rootfs/boot/recovery build được (nếu cần); hash ảnh ghi lại; **chỉ flash
   khi người dùng xác nhận**; sau flash (nếu có) kiểm chứng boot + mở được
   NovaBrowser.
5. Tài liệu người dùng `docs/novabrowser.md` (cách dùng, giới hạn, bàn phím
   ảo, offline/reader, download, bảo mật, giấy phép); CHANGELOG/memory.

## 4. Cấu trúc thư mục & cấu hình đề xuất

```
tools/
├── gecko/                         # fork/build NovaBrowser (Phase 1+)
│   ├── README.md                  # cách lấy nguồn, build, áp branding, giấy phép
│   ├── source.lock                # ESR tag + URL tarball + sha256
│   ├── mozconfig/
│   │   └── aarch64-musl-release   # khung, xác minh theo aports Alpine
│   ├── patches/
│   │   ├── series
│   │   └── 0001-branding-novabrowser.patch … (nhỏ, tách mục đích)
│   ├── branding/
│   │   ├── name.txt               # NovaBrowser
│   │   ├── icon-256.png / icon-512.png   # tự tạo, không dùng logo Firefox
│   │   └── LICENSE-art.txt
│   ├── policies/
│   │   ├── policies.json          # DisableTelemetry, DisablePocket, NoUpdater,
│   │   │                          # DownloadDirectory, Homepage, Search, blocklist…
│   │   └── autoconfig.js
│   ├── prefs/
│   │   └── novabrowser.js         # user.js mặc định (software WebRender, process count…)
│   └── scripts/
│       ├── fetch-source.sh        # tải nguồn theo source.lock (không commit nguồn)
│       ├── build.sh               # container/qemu/cross → binary NovaBrowser
│       ├── package-geckoroot.sh   # cập nhật /opt/geckoroot atomic + SHA256SUMS
│       ├── deploy-test.sh         # đẩy lên máy qua tools/ssh-exec.py
│       └── sync-esr.sh            # đổi tag ESR, rebase patch, build, verify
├── display-bridge/                # Phase 0–2: cầu nối hiển thị cho Gecko
│   ├── README.md
│   ├── xorg/                      # phương án A: xorg.conf.d + start script
│   │   ├── 10-fbdev.conf
│   │   ├── 20-libinput-touch.conf
│   │   └── start-novabrowser.sh
│   ├── wayland/                   # phương án B (nếu chọn): compositor wl_shm
│   │   └── ... (Rust Cargo project hoặc script weston)
│   └── input/                     # OSK → XTest/uinput; map phím/cử chỉ
└── (không sửa tools/browser-rs, tools/browser trong 4 phase)

/opt/geckoroot/                    # trên máy — bền, giống /opt/chromeroot
/opt/state/novabrowser/            # profile, downloads, cache giới hạn
/opt/apps/novabrowser/app.conf     # NAME=NovaBrowser, EXEC=/usr/bin/novabrowser
```

`mozconfig` khung (chỉ tham khảo, **xác minh từng cờ** theo APKBUILD Alpine):

```
# Nguồn: aports community/firefox (musl/aarch64) — điều chỉnh khi triển khai
ac_add_options --enable-application=browser
ac_add_options --enable-release
ac_add_options --enable-optimize
ac_add_options --disable-debug
ac_add_options --disable-tests
ac_add_options --disable-crashreporter
ac_add_options --disable-updater
ac_add_options --with-branding=browser/branding/novabrowser
ac_add_options --enable-default-toolkit=cairo-gtk3        # X11 (A) hoặc cairo-gtk3-wayland (B)
# Cross aarch64: dùng đúng cấu hình sysroot/musl từ aports; không tự đoán cờ.
```

Lưu ý tên/đường dẫn: binary/package có thể là `/usr/bin/novabrowser` (wrapper
script khởi động `/opt/geckoroot/…/firefox` trong chroot với DISPLAY/WAYLAND
và profile đúng), tile app `/opt/apps/novabrowser/app.conf` + icon tự tạo.

## 5. Prompt con cho Phase 0 (Gecko feasibility spike)

````text
Bạn là kỹ sư hệ thống senior làm việc trên repo NovaLinux tại D:\os-system\LinuxViolet
(Git Bash: /d/os-system/LinuxViolet). Triển khai CHỈ Phase 0 của
docs/GECKO_BROWSER_ROADMAP.md — khảo sát tính khả thi của trình duyệt dựa trên
Firefox/Gecko (đã được người dùng chọn Fork Gecko/Firefox) trên máy violet.
KHÔNG build Firefox từ source ở Phase 0, KHÔNG làm Phase 1–3, KHÔNG sửa
tools/browser-rs, tools/browser, tools/shell*, build/make_rootfs.sh; KHÔNG flash,
KHÔNG commit/push.

ĐỌC TRƯỚC: docs/GECKO_BROWSER_ROADMAP.md (toàn bộ, đặc biệt §0, §1, §3 Phase 0),
docs/BROWSER_AUDIT.md, docs/browser.md (khuôn /opt/chromeroot + handoff DRM),
docs/ARCHITECTURE.md, docs/HARDWARE_AUDIT.md (RTC 1970/time-sync, kgsl không
Mesa), build/make_rootfs.sh (Alpine 3.25 aarch64 musl), tools/ssh-exec.py.

MỤC TIÊU PHẢI CHỨNG MINH TRÊN MÁY THẬT:
1. Dựng /opt/geckoroot (bền, giống /opt/chromeroot): tải gói Alpine
   latest-stable aarch64 cho firefox/firefox-esr (kiểm tra APKINDEX xem có
   gói và deps không; nếu thiếu ghi rõ) + deps GTK3/NSS/ICU/fontconfig/
   harfbuzz/freetype + font OFL Roboto/Noto tiếng Việt; giải nén, mount
   /proc /sys /dev /dev/pts /dev/shm, resolv.conf, profile trong
   /opt/state/novabrowser-gecko.
2. Display bridge: thử A trước — Xorg + xf86-video-fbdev trên /dev/fb0
   (kernel có CONFIG_DRM_FBDEV_EMULATION=y) + xf86-input-libinput cho touch
   (hoặc thử modesetting nếu fbdev không lên); nếu A thất bại, thử B —
   weston --use-pixman hoặc compositor wl_shm tối giản (log lỗi nguyên văn).
   Chụp màn hình PPM chứng minh một cửa sổ test hiện fullscreen 1080x2340.
3. Chạy Firefox trong /opt/geckoroot qua bridge (X11: MOZ_ENABLE_WAYLAND=0,
   --no-remote --profile /opt/state/novabrowser-gecko/profile; ép render phần
   mềm: LIBGL_ALWAYS_SOFTWARE=1, MOZ_X11_EGL=0, prefs
   gfx.webrender.software=true; nếu sandbox kernel chưa hỗ trợ thì dùng tạm
   MOZ_DISABLE_CONTENT_SANDBOX=1 và ghi rõ chỉ để đo). Mở:
   https://example.com, https://vi.wikipedia.org, một trang tin tiếng Việt.
   Nếu lỗi chứng chỉ do RTC 1970, chạy time-sync/NTP trước rồi thử lại;
   KHÔNG bỏ qua xác thực chứng chỉ.
4. Input: cuộn trang bằng chạm (touch evdev → X pointer) và gõ URL vào
   omnibox bằng đường bàn phím ảo (thử /dev/uinput với CONFIG_UHID hoặc
   XTest/xdotool; nếu không có bàn phím ảo sẵn, dùng chương trình nhỏ gửi
   key qua uinput/XTest để chứng minh đường gõ; Telex để Phase 2).
5. Đo và ghi vào docs/gecko-phase0-report.md (>=2 lần): thời gian khởi động
   Firefox, thời gian mở example.com và vi.wikipedia tới nội dung, tổng RSS
   mọi tiến trình firefox (rảnh / sau tải trang), CPU% 5s rảnh, cuộn (hash
   vùng nội dung trước/sau), phiên bản Firefox + sha256 các apk; thử
   dom.ipc.processCount=1 + tắt telemetry/Pocket/updater.
6. Khảo sát build source (KHÔNG build): đọc APKBUILD firefox/firefox-esr
   (Alpine aports) hoặc mozilla-esr tarball; kiểm host WSL: clang/lld/node/
   nasm/python3, đĩa trống, RAM; ước tính thời gian/đĩa/đường build; ghi vào
   báo cáo và chốt trong docs/gecko-decisions.md: mức fork L1/L2/L3, display
   backend A/B/C, kênh ESR, phạm vi UI, codec (kèm mặc định đề xuất trong
   tài liệu lộ trình).

RÀNG BUỘC VẬN HÀNH:
- Rootfs là initramfs RAM; /opt bền (106GB); hot-swap vào /opt và /opt/apps
  không cần flash. Shell đang giữ DRM: thử dùng /opt/apps/novabrowser/app.conf
  để shell quét tile và mở (app ghi /opt/state/after_app + SIGSTOP đúng như
  docs/browser.md), hoặc quy trình đã ghi trong docs/browser.md; không kill
  shell bừa. Màn hình tự tắt 60s, lệnh debug đầu có thể bị nuốt.
- SSH: tools/ssh-exec.py (xem cách các script khác dùng). Chạy lệnh nặng trên
  máy cần cân nhắc RAM 6GB.
- Nếu một mục không đạt: ghi rõ “chưa đạt” + log lỗi + nguyên nhân gốc + đề
  xuất; không đánh dấu đạt khống.

ĐẦU RA:
- docs/gecko-phase0-report.md (môi trường, gói/phiên bản/sha256, lệnh khởi
  động bridge + Firefox, ảnh PPM, bảng đo gate 1–7, lỗi gặp phải, giới hạn,
  khảo sát build).
- docs/gecko-decisions.md (L1/L2/L3, backend A/B/C, ESR, UI scope, codec —
  điền quyết định/số liệu Phase 0, mục nào còn chờ người dùng thì ghi rõ).
- Cập nhật append-only: CHANGELOG.md, CHANGELOG/2026-12-19.md,
  .workbuddy-ai/memory/2026-12-19.md (và bản VQEAFEngine),
  docs/README.md thêm link; không sửa mục cũ.
- Báo cáo cuối ngắn: đã chứng minh gì bằng số đo nào, gate nào đạt/chưa đạt,
  file đã đổi, việc còn lại cho Phase 1 (chưa làm).
````

## 6. 5 câu hỏi cấu hình cần chốt (ngoài quyết định Fork Gecko/Firefox)

| # | Câu hỏi | Lựa chọn | Đề xuất mặc định |
|---|---|---|---|
| **Q1** | **Mức fork?** (theo §1.1) | **L1** package-fork (Firefox Alpine + policies/branding/overlay, không tự build source) · **L2** source fork (build Firefox ESR từ nguồn + patch queue, sản phẩm “NovaBrowser”) · **L3** deep fork UI/widget backend | **L1 ở Phase 0 để chứng minh hiển thị/hiệu năng; mục tiêu L2 ở Phase 1 nếu khảo sát build khả thi; nếu không, dùng L1 có kiểm soát và ghi ADR** |
| **Q2** | **Display backend?** | **A** Xorg + fbdev + libinput (X11, GTK3 `cairo-gtk3`) · **B** Wayland compositor phần mềm (weston pixman / compositor Rust `wl_shm`) · **C** widget backend Gecko riêng (rất lớn) | **Thử A trước** (dễ nhất trên kernel có fbdev emulation, không cần EGL); B là phương án kế; C chỉ khi A+B thất bại |
| **Q3** | **Bản Firefox & nguồn build?** | **A** ESR mới nhất khả dụng (Alpine aports / mozilla-esr), ưu tiên ổn định + vá CVE · **B** Firefox release kênh nhanh · **C** tự chọn bản khác | **A — ESR**; ghim tag + sha256, lịch sync ESR định kỳ |
| **Q4** | **Phạm vi UI?** | **A** Giữ UI/chrome Firefox, chỉ đổi branding (tên/icon/trang chủ/prefs/policies) + chỉnh toolbar vừa phải · **B** Tùy biến sâu UI Nova (XUL/WebExt/GTK patches nhiều, gãy khi lên ESR) | **A** cho 4 phase này; ghi rõ UI không phải bản sao Chrome; tránh patch C++ lớn |
| **Q5** | **Media codec & on-screen keyboard path?** | Codec: **A** chỉ codec mở builtin (Opus/Vorbis/VP8/VP9/AV1) · **B** thêm H.264/AAC qua ffmpeg hệ thống (kiểm giấy phép LGPL/GPL) · **C** có DRM/Widevine (không hỗ trợ). Bàn phím ảo: `uinput` vs XTest | **A** codec mở; H.264/AAC chỉ nếu bạn chấp nhận giấy phép ffmpeg (B); không DRM; bàn phím ảo ưu tiên `uinput` (kiểm `/dev/uinput`), fallback XTest |

> Ghi câu trả lời vào `docs/gecko-decisions.md` (append-only) trước khi chạy
> Phase 1; các quyết định phát sinh từ số đo Phase 0 được cập nhật tại đó.

## 7. Quy ước chống gãy

1. Một phiên = một phase; không sang phase sau khi Exit Gate trước chưa đạt
   (hoặc ADR ghi rõ hạ phạm vi).
2. Mọi phase: script tái lập (`fetch/package/build`), báo cáo đo trên máy
   (`docs/gecko-phaseN-report.md`), ảnh PPM/hash, cập nhật CHANGELOG + daily +
   memory.
3. Không sửa `tools/browser-rs`, `tools/browser`, `tools/shell*` ngoài phạm vi
   ghi trong phase; không revert thay đổi agent khác; tệp CRLF/LF vá bằng
   Python binary mode.
4. Không commit nguồn Firefox vào repo: chỉ patch queue + script + sha256;
   tôn trọng MPL-2.0 và chính sách thương hiệu Mozilla.
5. Không flash boot/recovery nếu chưa có xác nhận người dùng; nhớ rootfs là
   initramfs nên mọi hot-swap mất sau reboot (trừ trong `/opt`).
6. Giấy phép: mọi thư viện/font/codec mới ghi vào `docs/third-party-licenses.md`
   ngay khi đưa vào `/opt/geckoroot` hoặc rootfs.
