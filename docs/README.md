# Tài liệu NovaLinux (violet)

Bộ tài liệu cho bản Linux chạy trực tiếp trên Redmi Note 7 Pro ("violet",
Snapdragon 675 / SM6150), không dùng Android userspace, không LVGL.

| Tài liệu | Nội dung |
|---|---|
| [CHANGELOG.md](../CHANGELOG.md) | Nhật ký thay đổi theo phiên bản ABI/SDK QEAF (v8/v7/v6…) và các đợt UI Browser, Gallery, Music, download manager; bản build mới nhất |
| [PROJECT_AUDIT.md](PROJECT_AUDIT.md) | Milestone 0: kiểm kê toàn repo, trạng thái từng thành phần, bằng chứng runtime, blocker |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Kiến trúc as-is/to-be, ánh xạ thành phần, quyết định và khoảng trống |
| [HARDWARE_AUDIT.md](HARDWARE_AUDIT.md) | Kiểm toán phần cứng đầy đủ 2026-12-16: mức bằng chứng E1–E8, bảng toàn subsystem, khoảng trống, việc cần máy thật |
| [HARDWARE_COMPATIBILITY.md](HARDWARE_COMPATIBILITY.md) | Bảng tương thích phần cứng với bằng chứng và hạn chế |
| [KERNEL_DRIVER_MATRIX.md](KERNEL_DRIVER_MATRIX.md) | Ma trận từng driver: CONFIG trong `.config` thật, built-in, có bind runtime hay không, trạng thái |
| [DEVICE_TREE_AUDIT.md](DEVICE_TREE_AUDIT.md) | Cây include DTS violet, node đã có, khoảng trống (BT GPIO, sensor, GNSS…), đề xuất sửa DT |
| [DRIVER_STATUS.md](DRIVER_STATUS.md) | Trạng thái driver/subsystem, config, firmware và blocker |
| [FIRMWARE_INVENTORY.md](FIRMWARE_INVENTORY.md) | Kho firmware, nguồn, SHA-256, phụ thuộc và trạng thái |
| [FIRMWARE_SOURCE_INDEX.md](FIRMWARE_SOURCE_INDEX.md) | Nguồn driver/firmware đã xác minh trên Internet: repo, tổ chức, nhánh, SHA (hoặc UNKNOWN), license, khả năng port |
| [DRIVER_PORTING_GUIDE.md](DRIVER_PORTING_GUIDE.md) | Cách port từng driver còn thiếu (BT, audio, sensors, camera, modem/GNSS) + cổng kiểm tra tương thích |
| [HARDWARE_DIAGNOSTICS.md](HARDWARE_DIAGNOSTICS.md) | Bộ script chỉ-đọc `tools/diagnostics/`: cách chạy trên máy/WSL, quy tắc an toàn, đọc kết quả |
| [HARDWARE_TEST_PLAN.md](HARDWARE_TEST_PLAN.md) | Kế hoạch test thủ công theo subsystem, tiêu chí pass, mẫu báo cáo |
| [clipboard.md](clipboard.md) | Clipboard hệ thống nhiều mục, định dạng lưu, API `nv_clip_*`, điểm nối UI, cỡ chữ hệ thống 85–150% |
| [keyboard.md](keyboard.md) | Một bàn phím hệ thống cho toàn OS: nguồn sự thật, quy ước, overlay bàn phím QEAF, picker clipboard Wi-Fi/thư mục, prompt không tự vẽ bàn phím |
| [BUILD_SYSTEM.md](BUILD_SYSTEM.md) | Quy trình build, artifact/hash, khoảng trống và CLI `nova` đề xuất |
| [SECURITY_DESIGN.md](SECURITY_DESIGN.md) | Hiện trạng bảo mật và thiết kế đích (quyền, sandbox, chữ ký, OTA) |
| [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md) | Lộ trình 7 milestone, điều kiện nghiệm thu và thứ tự công việc |
| [novalinux.md](novalinux.md) | Tổng quan hệ thống: phần cứng, chuỗi boot, initramfs, phân vùng, USB networking, store, recovery, build, flash, hạn chế đã biết |
| [ui.md](ui.md) | Launcher: hệ lưới 4 cột (16 dp margin/gutter), status bar, các màn hình, Control Center, bàn phím ảo + Telex tiếng Việt, OOBE/PIN, cử chỉ điều hướng, recent apps, preview trên host, build và test trực tiếp trên máy |
| [camera.md](camera.md) | Ứng dụng camera UVC (`nova-camera`): V4L2 trên `/dev/video*`, preview, chụp JPEG, quay AVI MJPG/YUY2, lưu `/opt/state/DCIM`, build/test và giới hạn |
| [browser.md](browser.md) | Trình duyệt Rust `nova-browser`: Chromium trong `/opt/chromeroot` + CDP, UI Vivaldi-style (bottom toolbar, start page, tabs, menu, sheets), download manager, store bền vững, build/deploy, debug channel và giới hạn |
| [nova-browser-c-updates.md](nova-browser-c-updates.md) | Trình duyệt C dự phòng `nova-browser-c`: menu nhấn giữ tải ảnh/sao chép link-văn bản, metadata/favicon, copy-paste dùng kho chung, giao diện Chrome-like |
| [youtube.md](youtube.md) | App YouTube: chế độ Chromium không chrome, tile hệ thống, playback 360p đã đo, audio tai nghe và giới hạn DRM/hiệu năng |
| [media-libraries.md](media-libraries.md) | Thư viện OS native: `nova-music-player` (Rust, MP3/WAV, mpg123/aplay) và `nova-video-player` (MP4/WebM qua Chromium), app `nova-music`/`nova-music-player`/`nova-gallery`, Material Icons, test và giới hạn |
| [BROWSER_AUDIT.md](BROWSER_AUDIT.md) | Milestone 0 của trình duyệt: kiểm kê chức năng với nhãn Implemented/Partially/Blocked/Not Implemented, bằng chứng đo trên máy 2026-12-13 và khoảng trống |
| [ui-prompt.md](ui-prompt.md) | Prompt spec ngắn gọn cho việc chỉnh UI launcher bằng AI: lưới bắt buộc, quy tắc code, quy trình kiểm chứng |
| [qeaf.md](qeaf.md) | Runtime QEAF: định dạng `.qeapp` / `.vqea` / `.vqea-run`, module `.qen`, ABI v2–v8, fixed-base 0x40000000, lifecycle, quyền, installer, công cụ build |
| [rust-qeapp-prompt.md](rust-qeapp-prompt.md) | Prompt spec tự chứa để tích hợp Rust vào đường build QEAPP: khoảng trống đã đo, ràng buộc ABI v6, bẫy linker/libc, tiêu chí nghiệm thu |
| [bluetooth.md](bluetooth.md) | Kiến trúc WCN3990 (Wi-Fi + BT), HSUART/regulator/Device Tree, khác biệt mainline vs downstream CAF, BlueZ userspace, trạng thái bring-up thực tế và hướng port |
| [telephony.md](telephony.md) | SIM/telephony trên SM6150: UIM trong modem baseband, QRTR/QMI, trạng thái đo được trên NovaLinux và hướng hoàn thiện |
| [audio.md](audio.md) | Âm thanh: ADSP/Bolero/WCD937x/TAS2563, BlueALSA A2DP (nhạc qua Bluetooth), soundcard nội bộ, chẩn đoán và giới hạn ACDB |
| [downloads.md](downloads.md) | Thư viện/download manager của browser: `browser-download`, CDP Page/Browser download events, tiến trình, huỷ, đồng bộ thư mục, UI Tải xuống, bảo mật và cài gói `.qeapp` |
| [gesture.md](gesture.md) | NovaGesture Core: kiến trúc nhận diện cử chỉ điều hướng, state machine, phân xử xung đột, cấu hình và kiểm thử |
| [http-server.md](http-server.md) | HTTP server `tools/serve.py` phục vụ `out/` (ảnh boot/recovery, store) qua RNDIS: cách chạy, kiểm tra, lỗi thường gặp, prompt mẫu |
| [http-server-prompt.md](http-server-prompt.md) | Prompt spec ngắn gọn để AI/agent bật và kiểm chứng HTTP server: ràng buộc, tích hợp, định nghĩa hoàn thành |
| [usb.md](usb.md) | "Use USB for": nhận diện cắm cáp, 3 chế độ charge/MTP/tether, đổi gadget configfs, MTP qua FunctionFS (cây thư mục ảo, không UMS), kiểm chứng và hạn chế |
| [wifi.md](wifi.md) | Wi-Fi: kiến trúc QRTR/WLFW, chuỗi `wifi-up.sh`, BDF/cal, `icnss`/`qcacld`, `wpa_supplicant`/`wifi-join`, UI launcher, build và xử lý sự cố |
| [wifi-prompt.md](wifi-prompt.md) | Prompt spec tự chứa để AI/agent duy trì/sửa tính năng Wi-Fi: ràng buộc an toàn, hợp đồng script, checklist kiểm chứng, mẫu báo cáo |

Mã nguồn chính:

- `build/` — script build kernel, initramfs, recovery, boot image.
- `rootfs-overlay/` — overlay của hệ thống thường (init PID 1, `qeaf-install`).
- `rootfs-overlay-recovery/` — overlay recovery (UI cảm ứng, `flash-image`, `flash-novalinux`, `restore-lineage`).
- `tools/shell/` — shell chính `nova-shell`: UI trên cây node VQE (VQGraphies, TTF tiếng Việt), nền tảng DRM/KMS qua `nova-ui`.
- `tools/vqg/` — engine đồ hoạ VQE nhúng (renderer, layout, font `stb_truetype`; không LVGL).
- `tools/launcher/` — launcher cũ trực tiếp DRM/KMS (fallback từ Settings).
- `tools/ui-kit/` — framebuffer + evdev + nhận diện cử chỉ (`nova-ui.c/h`).
- `tools/browser-rs/` — trình duyệt Rust `nova-browser` (UI nova-ui + Chromium
  qua CDP trong `/opt/chromeroot`); build/deploy trong `scripts/`.
- `tools/browser/` — trình duyệt C cũ (WML/HTML + QuickJS), giữ làm fallback;
  `/opt/test/nova-browser.c` trên máy là bản dự phòng.
- `tools/camera/` — camera UVC `nova-camera` (V4L2 + chụp/quay).
- `tools/qeaf/` — runtime QEAF (`qeaf-run`), loader `.qen`, công cụ đóng gói.
- `out/` — ảnh boot/recovery và repo ứng dụng tĩnh (`out/apps`).

Quy ước an toàn khi thao tác trên máy thật:

- Chỉ ghi phân vùng `boot` hoặc `recovery` khi có xác nhận rõ ràng của người dùng.
- Không ghi `userdata` (chứa store `/opt/apps`) trừ khi được yêu cầu riêng.
- Mọi lần flash phải kèm SHA-256 và đọc lại để xác minh; bằng chứng thành công
  phải là kết quả đo thật (VERIFIED, sha đọc lại, mắt người dùng), không phải giả định.
- Không eject ổ đĩa Windows `F:` (volume chứa dump OTA).
