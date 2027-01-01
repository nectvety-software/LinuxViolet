# Tài liệu NovaLinux (violet)

Bộ tài liệu cho bản Linux chạy trực tiếp trên Redmi Note 7 Pro ("violet",
Snapdragon 675 / SM6150), không dùng Android userspace, không LVGL.

> **Quy tắc không dùng Alpine (bắt buộc):** mọi việc phát triển mới trên
> **Nova Native Userspace** phải theo
> [`.agents/prompts/nova-native-no-alpine.md`](../.agents/prompts/nova-native-no-alpine.md):
> không thêm minirootfs/`apk`/BusyBox/musl từ Alpine vào nhánh native; daemon
> ngoài phải build từ source upstream với musl/zig của dự án và khai báo
> manifest. Nhánh legacy Alpine chỉ còn để rollback. Điểm bắt đầu:
> [NOVA_NATIVE_ARCHITECTURE.md](NOVA_NATIVE_ARCHITECTURE.md),
> [ALPINE_INDEPENDENCE_AUDIT.md](ALPINE_INDEPENDENCE_AUDIT.md),
> [NATIVE_BUILD_GUIDE.md](NATIVE_BUILD_GUIDE.md).

| Tài liệu | Nội dung |
|---|---|
| [CHANGELOG.md](../CHANGELOG.md) | Nhật ký thay đổi theo phiên bản ABI/SDK QEAF (v9/v8/v7/v6…) và các đợt UI Browser, Gallery, Music, download manager; bản build mới nhất |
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
| [fonts.md](fonts.md) | Font & cỡ chữ hệ thống: quy tắc outline/không pixel, cài đặt Hiển thị → Tùy chỉnh hiển thị (phông chữ, cỡ chữ, độ đậm, nghiêng, thu phóng), file `/opt/state/font_*`, cách nova-ui/shell/QEAF áp dụng và giới hạn |
| [keyboard.md](keyboard.md) | Một bàn phím hệ thống cho toàn OS: nguồn sự thật, quy ước, overlay bàn phím QEAF, picker clipboard Wi-Fi/thư mục, prompt không tự vẽ bàn phím |
| [BUILD_SYSTEM.md](BUILD_SYSTEM.md) | Quy trình build, artifact/hash, khoảng trống và CLI `nova` đề xuất |
| [ALPINE_INDEPENDENCE_AUDIT.md](ALPINE_INDEPENDENCE_AUDIT.md) | Kiểm toán phụ thuộc Alpine (build-time, runtime, BusyBox, musl, daemon), hợp đồng hành vi, đề xuất thay thế Rust và trạng thái từng hạng mục |
| [NOVA_NATIVE_ARCHITECTURE.md](NOVA_NATIVE_ARCHITECTURE.md) | Kiến trúc Nova Native Userspace: ranh giới kernel/userspace, mô hình tiến trình, crate map, quy ước phụ thuộc, hai nhánh rootfs và lộ trình |
| [NATIVE_BUILD_GUIDE.md](NATIVE_BUILD_GUIDE.md) | Build userspace Rust cho `aarch64-unknown-linux-musl` trên Ubuntu/WSL không cần Alpine SDK: yêu cầu, lệnh, artifact, manifest, kiểm tra và rollback |
| [NOVA_INIT.md](NOVA_INIT.md) | `nova-init` PID 1: chế độ chạy, cấu hình service, vòng đời/restart, signal/reap/shutdown, mount API fs, kiểm thử host/namespace và giới hạn |
| [NOVA_SERVICE_MANAGER.md](NOVA_SERVICE_MANAGER.md) | `nova-serviced`/`nova-service-cli`: IPC Unix socket, cấu hình TOML, vòng đời service, CLI, cùng các lớp syscall mount/device/network/storage đã thêm ở giai đoạn D |
| [NOVA_PACKAGE_MANAGER.md](NOVA_PACKAGE_MANAGER.md) | `.nvpkg` + `nova-pkg`: format ustar, chữ ký HMAC-SHA256, keyring, package DB, install/remove/upgrade/rollback/verify, và công cụ `nova-recovery` an toàn (giai đoạn E) |
| [USB_DEBUGGING.md](USB_DEBUGGING.md) | Chế độ USB (`charge/tether/debug`), gadget configfs, DHCP Rust trên RNDIS, SSH Dropbear tự build từ upstream với musl/zig, console quản trị và bảo mật |
| [COMPATIBILITY_MATRIX.md](COMPATIBILITY_MATRIX.md) | Đối chiếu 25 tính năng phần cứng Redmi Note 7 Pro (màn hình, cảm ứng, GPU, sạc/pin/USB, bộ nhớ, cảm biến, xoay, đèn pin, phím, BT, Wi-Fi, rung, âm thanh, camera, ngủ sâu, GPS, IR, tai nghe, gọi/SMS, CPU, vân tay, FM) trên Nova Native |
| [GPU_ACCELERATION_AUDIT.md](GPU_ACCELERATION_AUDIT.md) | Audit GPU Adreno 612: Adreno 612 chạy thật qua Turnip Vulkan KGSL + Vulkan loader + Mesa Zink/EGL/GLES2 (aarch64 musl), firmware LineageOS 23.2, các lỗi đã gặp, kiểm thử trên máy; CPU renderer vẫn là mặc định/fallback |
| [GPU_ACCELERATION_AARCH64.md](GPU_ACCELERATION_AARCH64.md) | Hướng dẫn build runtime GPU aarch64 musl: Mesa 26.3.2 (Turnip KGSL + Zink), Vulkan-loader 1.4.363, libdrm, firmware; backend VQE `vqg_gles` (`VQG_BACKEND=gles`), hook `NOVA_UI_GLES` trong nova-ui, `tools/gpu/build_vqg_gles.sh`, stage runtime |
| [GPU_CPU_AUDIT_2026-12-31.md](GPU_CPU_AUDIT_2026-12-31.md) | Audit & tối ưu GPU/CPU 31/12: KGSL/Vulkan/Turnip, firmware GPU, `nv_cpu_boost()` tự chữa cpufreq, schedutil; **§6 (01/01): OpenGL ES/EGL mở khoá qua Zink trên Turnip-KGSL (EGL 1.5, GLES 3.2), số đo CPU vs GPU** |
| [performance/GPU_ACCELERATION_REPORT.md](performance/GPU_ACCELERATION_REPORT.md) | Số đo GPU: Turnip probe, EGL/GLES `zink Vulkan 1.3(Turnip Adreno 612)`, VQE CPU 24,9 FPS vs GPU 16,1 FPS trên cảnh 720×1560, GPU busy/nhiệt/tần số, giới hạn readback |
| [MESA_SOFTPIPE_AARCH64.md](MESA_SOFTPIPE_AARCH64.md) | Cross-build Mesa softpipe + EGL + GLES2 cho aarch64 musl bằng zig (libdrm sysroot, workaround meson/lld), artifact thật và phần còn chặn (musl động) |
| [FLASH_WORKFLOW.md](FLASH_WORKFLOW.md) | Quy trình build rootfs/boot image (legacy + native), vào recovery, nạp ảnh có sha256/read-back, tự động hoá qua MCP (`exec`, `flash_image`), tự cập nhật từ native và rollback |
| [UEFI_BOOT_CHAIN.md](UEFI_BOOT_CHAIN.md) | Chuỗi boot PBL→XBL→ABL (UEFI Qualcomm) trên violet, tầng nào thay được, đường EDK2/edk2-msm cho SM6150, rủi ro và lộ trình UEFI cho NovaLinux |
| [UEFI_SM6150_SURVEY.md](UEFI_SM6150_SURVEY.md) | Khảo sát port EDK2 cho SM6150/violet: phần cứng ↔ DXE driver, chiến lược tái dùng binary XBL, build plan, rủi ro và cổng nghiệm thu |
| [OOBE.md](OOBE.md) | Chuỗi thiết lập ban đầu 12 bước (ngôn ngữ/khu vực/bàn phím/múi giờ, mạng, license, tài khoản, PIN, restore, quyền riêng tư), state files, cách chạy lại và đối chiếu với mô tả OOBE kiểu Windows |
| [HOST_GUI.md](HOST_GUI.md) | Cửa sổ SDL2 tương tác chạy shell VQE trên PC (`SDL=1 preview.sh`), cách input chuột/phím thành touch, và giới hạn |
| [SECURITY_DESIGN.md](SECURITY_DESIGN.md) | Hiện trạng bảo mật và thiết kế đích (quyền, sandbox, chữ ký, OTA) |
| [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md) | Lộ trình 7 milestone, điều kiện nghiệm thu và thứ tự công việc |
| [novalinux.md](novalinux.md) | Tổng quan hệ thống: phần cứng, chuỗi boot, initramfs, phân vùng, USB networking, store, recovery, build, flash, hạn chế đã biết |
| [ui.md](ui.md) | Launcher: hệ lưới 4 cột (16 dp margin/gutter), status bar, các màn hình, Control Center, bàn phím ảo + Telex tiếng Việt, OOBE/PIN, cử chỉ điều hướng, recent apps, preview trên host, build và test trực tiếp trên máy; font/cỡ chữ theo cài đặt OS xem `fonts.md` §15.33 |
| [camera.md](camera.md) | Ứng dụng camera UVC (`nova-camera`): V4L2 trên `/dev/video*`, preview, chụp JPEG, quay AVI MJPG/YUY2, lưu `/opt/state/DCIM`, build/test và giới hạn |
| [GECKO_BROWSER_ROADMAP.md](GECKO_BROWSER_ROADMAP.md) | Lộ trình trình duyệt NovaBrowser theo mã nguồn mở Firefox (Fork Gecko/Firefox, quyết định 2026-12-19): display bridge, 4 phase có Exit Gate, mức fork L1/L2/L3, cấu trúc `tools/gecko` + `tools/display-bridge`, prompt Phase 0, 5 câu hỏi chốt cấu hình |
| [gecko-decisions.md](gecko-decisions.md) | 5 quyết định cấu hình chốt (mức fork L1, backend Xorg+fbdev+libinput, ESR mới nhất, UI stock + branding/policies, codec mở không DRM + OSK uinput/XTest) kèm kết quả Phase 0 điền vào và 4 quyết định tiếp theo |
| [gecko-phase0-report.md](gecko-phase0-report.md) | Báo cáo Phase 0 NovaBrowser/Gecko: môi trường thiết bị, gói apk/version/sha256, kiến trúc display bridge A′ (Xorg modesetting + patch MSM) + lệnh chạy lại, bằng chứng PNG `docs/gecko-phase0/`, bảng gate 1–7, số đo RSS/CPU/thời gian tải, lỗi và workaround, khảo sát khả thi build L2 (APKBUILD/mozconfig/tarball 768 MiB/host) và việc còn lại Phase 1 |
| [NOVABROWSER_ROADMAP.md](NOVABROWSER_ROADMAP.md) | (Đã thay thế bởi GECKO_BROWSER_ROADMAP.md) Phương án trình duyệt Rust sạch `novabrowser` (không Chromium/V8/Gecko): 4 phase, ma trận crate, workspace Cargo.toml, prompt Phase 0 |
| [nova-browser-c-updates.md](nova-browser-c-updates.md) | Trình duyệt C dự phòng `nova-browser-c` (không Chromium): menu nhấn giữ tải ảnh/sao chép link-văn bản, metadata/favicon, copy-paste dùng kho chung, giao diện gọn kiểu trình duyệt |
| [media-libraries.md](media-libraries.md) | Thư viện OS native: `nova-music-player` (Rust, MP3/WAV, mpg123/aplay), video native `nova-video` (Rust + FFmpeg 9 dlopen, YUV fast path đa luồng, thư viện mô hình `vqeafengine-plyr-0.1.0.vqe`), app `nova-music`/`nova-gallery`, Material Icons, test và giới hạn |
| [os-libraries.md](os-libraries.md) | Thành phần UI hệ điều hành dạng thư viện `.vqe`: `org.novalinux.statusbar` (status bar/pin/glyph dùng chung), `keyboard`, `clipboard`, `gesture`, `ui`, `scrolling`, `home-indicator`, `flashlight` + bundle `osui`; resolve/link trong rootfs, đồng bộ VQEAFEngine, quy trình cập nhật |
| [scrolling.md](scrolling.md) | Thư viện cuộn màn hình `org.novalinux.scrolling`: touch slop/khóa trục, cộng dồn delta + clamp, hủy quán tính khi chạm, guard/nested scroll, reflow giữ anchor, fling giảm tốc hàm mũ + overscroll đàn hồi, VSync pacer 60/120 Hz, `work_allowed`, culling/tái sử dụng view, tích hợp shell (`NV_EV_DOWN`) và bảng lỗi thường gặp |
| [home-indicator.md](home-indicator.md) | Thư viện `org.novalinux.home-indicator`: thanh Home Indicator overlay mặc định trên mọi app (tự tương phản sáng/tối), safe area đáy 24 dp, input arbitration trong gesture inset (touch slop, vuốt lên Home, giữ Recents, vuốt ngang chuyển app trước/kế), handoff shell `prev`/`next`, tích hợp nova-ui/NovaGesture/QEAF/apps |
| [flashlight.md](flashlight.md) | Thư viện `org.novalinux.flashlight`: port `drv-power::flashlight` (PM6150L) qua LED class, node `led:switch_0|1` để đèn sáng thực, 3-bit level, Torch/Flash loại trừ, derate nhiệt 1000/500/200 mA tại 60/80 °C, fault bits; tích hợp Control Center/màn hình khóa/`nova-hw torch` |
| [app-startup.md](app-startup.md) | Chống màn hình trắng khi mở app: prefill nền theme, `nv_splash_draw()` dùng chung, launch card shell theo theme, splash + tải thumbnail dần cho app hệ thống (C/Rust), splash tổng quát trong `qeaf-run` cho mọi app QEAF, hợp đồng splash-first/incremental cho app/game QEAF |
| [face-id.md](face-id.md) | Face ID & Mật mã: màn hình quản lý Face ID/mật mã, công tắc, diện mạo thay thế, đổi mật mã, danh sách ứng dụng/cài đặt truy cập, khóa app & mở khóa màn hình; provider camera thật (`nova-faceid`, UVC/internal capture) + fallback mô phỏng/PIN; thêm **vân tay FPC1020** (thẻ Vân tay, đăng ký, công tắc mở khóa bằng vân tay) và **Kho bảo mật** (`nova-vault`: tạo/khoá/dỡ kho, tự khoá khi khoá máy, cổng vân tay/mật mã của Files & Gallery) |
| [fingerprint.md](fingerprint.md) | Vân tay FPC1020: bring-up driver/QSEECOM, giao thức trustlet `fpctzapp` (nhóm 3/4/10/11), provider `nova-fingerprint` (daemon socket `/tmp/nova-fpd.sock`, CLI enroll/verify/list/remove, DB `/opt/state/fingerprint/db.bin`), cạm bẫy sysfs_notify/IRQ, nối vào Cài đặt và giới hạn bảo mật |
| [boot-screen.md](boot-screen.md) | Splash bootloader (`splash` p73: nền đen, `NovaLinux Os` / `Redmi Note 7 Pro - Violet`, `make_splash.py`) và màn hình khởi động `nova-boot`: terminal nền đen font monospace DejaVu Sans Mono + fallback Roboto, log marker `[ OK ]`/`[WARN]`/`[FAIL]`, kiểm tra tương thích driver/firmware bằng `nova-drives hal`, double buffer + page flip chống nhấp nháy, giao thức `/run/boot-*`, bàn giao màn hình khóa/Home, preview host và giới hạn |
| [wallpaper.md](wallpaper.md) | Ứng dụng hệ thống `nova-wallpaper`: đặt ảnh/video làm hình nền tĩnh, hình nền động (NVLP Ken Burns / video lặp), hình nền màn hình chờ; định dạng gói NVLP v1, helper `nova-livewall`, kiến trúc cache/animation trong shell và kết quả kiểm thử thiết bị |
| [iot.md](iot.md) | Ứng dụng hệ thống `nova-iot` kết nối ESP32 / ESP32-S3 / ESP32-C6 qua Wi-Fi (UDP discovery + TCP console), Bluetooth (SPP RFCOMM + BLE GATT FFE0) và USB Type-C (ttyACM/ttyUSB, reset DTR/RTS); giao thức NovaIoT/1, giao diện cảm ứng, lưu trữ `/opt/state/iot_*`, build/preview/test host và blocker phần cứng (hci0 WCN3990, USB OTG/kernel config) |
| [nova-ai.md](nova-ai.md) | Ứng dụng **Nova AI** (`nova-ai`): chatbox trên model GGUF cục bộ (`/opt/model`, `llama-server` 127.0.0.1:8080, `-c 4096 -t 6 -np 1`), AI Agent định tuyến tất định (`ai_intent.c`) + retry chat, bảng công cụ OS/thiết bị (`ai_tools.c`), MCP server `nova-mcp` (stdio/`--listen 127.0.0.1:7331`), sheet xác nhận `exec`/`write_file`, kênh debug `appcmd`/`dump`, build rootfs và kết quả kiểm chứng trên máy |
| [ui-prompt.md](ui-prompt.md) | Prompt spec ngắn gọn cho việc chỉnh UI launcher bằng AI: lưới bắt buộc, quy tắc code, quy trình kiểm chứng |
| [qeaf.md](qeaf.md) | Runtime QEAF: định dạng gói duy nhất `.vqg` (các đuôi cũ `.qeapp` / `.vqea` / `.vqea-run` bị từ chối `ERROR FORMAT_UNSUPPORTED`), module `.qen`, ABI v2–v14 (v9 socket `net.internet`, v10 system overlay `ui.overlay`, v11 PCM audio, v12 GPU, v13 HTTP/HTTPS+gRPC, v14 Bluetooth), fixed-base 0x40000000, lifecycle, quyền, installer không giới hạn kích thước, công cụ build |
| [qeaf-libraries.md](qeaf-libraries.md) | Thư viện SDK QEAF header-only được mirror byte-for-byte từ VQEAFEngine vào `tools/qeaf/include/` (34 header, gồm thư viện mới `haptic`, `visual-feedback`, `cellular`, `audiofy`, `permissions`, `volume`, `fonts`, `render`, `json`, `http/http2`, ...); giới hạn ABI v9 và kiểm chứng mirror/compile |
| [drives.md](drives.md) | Tích hợp `REDMI-NOTE-7-PRO/drives` vào OS: vendor 19 crate Rust `no_std` + crate `drv-os`, CLI `nova-drives`, HAL 27 feature đối chiếu Linux kernel/driver, firmware ELF/MDT/BDF, protocol NMEA/SMS/IR/QMI, C ABI `libnova_drives.a` + `qeaf_drives_api()`, line-protocol `serve` cho hệ thống phân tán |
| [rust-qeapp-prompt.md](rust-qeapp-prompt.md) | Prompt spec tự chứa để tích hợp Rust vào đường build QEAPP: khoảng trống đã đo, ràng buộc ABI v6 prefix (ABI hiện hành v9), bẫy linker/libc, tiêu chí nghiệm thu |
| [bluetooth.md](bluetooth.md) | Kiến trúc WCN3990 (Wi-Fi + BT), HSUART/regulator/Device Tree, khác biệt mainline vs downstream CAF, BlueZ userspace, trạng thái bring-up thực tế và hướng port |
| [fm-radio.md](fm-radio.md) | Đài FM WCN3990: FM-HCI trên UART BT (`0x11`/`0x14`, wake `0xFD`), chuỗi lệnh chuẩn (ENABLE_SLIMBUS→ENABLE_RECV→SET_RECV_CONF→TUNE), firmware patch/NVM (`crbtfw21.tlv` 0x0002 + FM NVM trong `crnv21.bin`, tag 17 sửa), driver `qca-fm` `/dev/radio0` + mux `hci_qca`, `qca-fwload`, `fmctl`; trạng thái build/chưa flash, audio SLIMbus còn lại |
| [telephony.md](telephony.md) | SIM/telephony trên SM6150: UIM trong modem baseband, QRTR/QMI, trạng thái đo được trên NovaLinux và hướng hoàn thiện |
| [media-volume.md](media-volume.md) | Thư viện `.vqe` `org.novalinux.media-volume`: volume riêng cho Nhạc/Video — marker Media, gain phần mềm PCM S16 có ramp qua PCM `mediaplay`, tích hợp C Music/Rust Music/Video (mpg123 `VOLUME`, video chunk hook) |
| [audio-alert.md](audio-alert.md) | Thư viện `.vqe` `org.novalinux.alert`: điều khiển riêng chuông/thông báo và báo thức (PCM `ring`/`alarm` + `RingMaster`/`AlarmMaster` tách khỏi Media `SoftMaster`), built-in tone WAV, file WAV/MP3, loop/stop/DND, volume riêng qua central state |
| [audio-volume.md](audio-volume.md) | Cơ chế âm lượng trung tâm 4 luồng (Media/Nhạc, Chuông/Thông báo, Báo thức, Cuộc gọi): `nova-volume` state/seq/routing/mute/DND, HUD 4 luồng, phím cứng/headset giữ lặp, Control Center slider + chip chọn luồng, mixer `/usr/bin/volume-set`, package `.vqe` `org.novalinux.volume` |
| [audio.md](audio.md) | Âm thanh: ADSP/Bolero/WCD937x/TAS2563, BlueALSA A2DP (nhạc qua Bluetooth), soundcard nội bộ, chẩn đoán và giới hạn ACDB |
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
- `tools/browser/` — trình duyệt C dự phòng (WML/HTML + QuickJS, không
  Chromium); binary `nova-browser-c`, tile Browser của shell.
- `tools/camera/` — camera UVC `nova-camera` (V4L2 + chụp/quay).
- `tools/iot/` — ứng dụng IoT `nova-iot` (ESP32/ESP32-S3/ESP32-C6 qua Wi-Fi,
  Bluetooth SPP/BLE, USB Type-C; giao thức NovaIoT/1, preview host, unit test).
- `tools/nova-ai/` — ứng dụng Nova AI `nova-ai` (chatbox + AI Agent trên model
  GGUF cục bộ) và MCP server `nova-mcp` phơi bảng công cụ OS/thiết bị qua
  JSON-RPC 2.0; tài liệu `docs/nova-ai.md`.
- `tools/qeaf/` — runtime QEAF (`qeaf-run`), loader `.qen`, công cụ đóng gói.
- `out/` — ảnh boot/recovery và repo ứng dụng tĩnh (`out/apps`).

Quy ước an toàn khi thao tác trên máy thật:

- Chỉ ghi phân vùng `boot` hoặc `recovery` khi có xác nhận rõ ràng của người dùng.
- Không ghi `userdata` (chứa store `/opt/apps`) trừ khi được yêu cầu riêng.
- Mọi lần flash phải kèm SHA-256 và đọc lại để xác minh; bằng chứng thành công
  phải là kết quả đo thật (VERIFIED, sha đọc lại, mắt người dùng), không phải giả định.
- Không eject ổ đĩa Windows `F:` (volume chứa dump OTA).
