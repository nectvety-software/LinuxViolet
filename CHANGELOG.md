# Nhật ký thay đổi — NovaLinux (LinuxViolet)

> **Nhật ký theo ngày/giờ (bắt buộc cho sửa đổi lớn):**
> [`CHANGELOG/README.md`](CHANGELOG/README.md) · file mới nhất:
> [`CHANGELOG/2026-12-18.md`](CHANGELOG/2026-12-18.md) · prompt agent:
> [`.agents/prompts/ghi-changelog.md`](.agents/prompts/ghi-changelog.md).

Tài liệu này ghi thay đổi theo **phiên bản ABI / SDK QEAF** và theo các đợt
cập nhật ứng dụng hệ thống. Ngày theo định dạng `YYYY-MM-DD`.

## Trạng thái hiện tại

| Thành phần | Phiên bản / hỗ trợ |
|---|---|
| LinuxViolet `qeaf-run` | QEAPP native ABI **v2–v9** (v2–v6 → bảng v6, v7 → v7, v8 → v8, v9 → v9 + socket TCP/UDP `net.internet`) |
| VQEAF SDK | **0.1.0** (`VQEAF SDK 0.1.0`) |
| `qeaf-sim.exe` | VQEAFEngine `sdk/simulator/win32`: ABI v2–v9 (prebuilt cũ trên máy có thể v6; dùng bản dựng từ source) |
| Giới hạn gói `.qeapp`/`.qen` trên OS | **Không có** trần kích thước/số entry ở `qeaf-install`/`qen_loader`/`read_file`; staging ext4 `/opt/state`, chỉ giới hạn bởi dung lượng `/opt` và field `uint32` của QEN1 |
| Bảo mật cài đặt | `qeaf-verify` xác thực HMAC-SHA256 bắt buộc + Ed25519 `PUBLISHER.SIG` (nếu có), ZIP an toàn, manifest/arch/ABI/module trước khi giải nén; policy cập nhật cùng publisher + không hạ version; Files/Browser có màn hình lỗi |
| Ảnh boot/recovery mới nhất | `out/boot-novalinux.img` (`371e57eb…`, build 15:59 UTC = 22:59 UTC+7 ngày 18/12) / `out/recovery-novalinux.img` (`bd555733…`, build 15:59 UTC = 22:59 UTC+7) — **chưa flash**, xem mục “Home Indicator” bên dưới (bản đang flash trên máy là `e996712a…`/`75277cf5…`) |
| Hình nền | App hệ thống `Wallpaper`: ảnh/video → hình nền tĩnh/động cho Home & Lock (2 slot, fallback Lock→Home); gói NVLP v1 RGB565 mmap/8 fps, helper Rust `nova-livewall` (FFmpeg chroot) và Ken Burns cho ảnh |
| Home Screen drag | Kéo thả icon đa trang: Jiggle/Edit mode (+Xong, rung), lift shadow 118%, edge scroll 28 dp/450 ms + tạo trang mới, slot preview + reflow dồn ô, gộp thư mục (giữ 1 s / thả lên tile), lưu `/opt/state/home_layout` (`page,row,col`) bền qua restart |
| Control Center | Tab âm lượng Nhạc/Chuông/Báo thức/Gọi dùng Material Icons như HUD (portrait dưới slider, landscape trên header); lưới 10 tính năng 4×3 nhiều trang, long-press Jiggle/Edit + Xong, kéo thả cùng/khác trang, drag-to-edge 450 ms tạo/lật trang, lưu `/opt/state/cc_layout`; `nv_capture_long_press()` trong `org.novalinux.ui`; host preview + smoke `CC_HOST_TEST_PASS`; shell mới hot-swap `1e7af6dc…`, chưa flash ảnh `2493421f…`/`3ede15f4…` |
| Pin & icon | `nv_batt_capacity()` ổn định (kẹp 0..100, bù IR + OCV, Full→100, gauge kẹt thấp `cap<=5` dùng OCV toàn dải); trạng thái sạc khớp đúng `Charging`; glyph Material `nv_batt_glyph_cp` + màu `nv_batt_color`/`nv_sb_accent` dùng chung cho shell + mọi app; đã hot-swap toàn bộ binary app/shell/qeaf-run bản mới |
| Video local | `nova-video` Rust native (FFmpeg 9 dlopen, decoder 3 thread) + convert YUV fixed-point LUT/4 worker/nearest chroma, blit thẳng framebuffer, queue FIFO 6 frame + wallclock pacing, chỉ vẽ khi dirty; model `vqeafengine-plyr-0.1.0.vqe` vendor nguyên văn `plyr.rs`. Đo 1280×720 30 fps: **fps_1s=29.99, fps_avg=29.43, drops=0, conv_avg=8.79 ms** (baseline 3.6 fps/233 ms, có underrun → không còn underrun) |
| Âm lượng trung tâm | `org.novalinux.volume`: state `/opt/state/volume_state`, 4 luồng Media/Chuông/Báo thức/Cuộc gọi, `seq` event, routing marker (call > alarm > ring > media), mute/DND, mirror legacy; HUD 4 thanh, phím cứng/headset ±10 + hold 400/80 ms, CC slider + 4 chip; mixer riêng từng luồng: `SoftMaster` (media), `RingMaster` (PCM `ring`), `AlarmMaster` (PCM `alarm`), PA cố định 16 |
| Chuông / Báo thức riêng | `org.novalinux.alert` (`nova-alert.h/.c`, `libnova-alert.a`): phát tone dựng sẵn (chime/notify/alarm/urgent) hoặc WAV/MP3 qua PCM `ring`/`alarm`, loop/stop, DND chặn ring, alarm bỏ qua mute/DND, volume riêng giữ `selected`, lưu sound spec `/opt/state/alert_*_sound`, tick reap/loop/DND; đã hot-swap + test trên máy |
| Thư viện `.vqe` | 10 component `org.novalinux.*` + bundle `osui` (`statusbar`, `keyboard`, `clipboard`, `gesture`, `ui`, `volume`, `alert`, `media-volume`, `scrolling`, `home-indicator`), cài `/usr/share/vqe/` + `installed.json`; mọi app/shell/`qeaf-run`/Browser/Music/Video link cùng package đã resolve; mirror VQEAFEngine `libs/novalinux-osui/vqe` (41 gói `dist/vqe`, bundle chính 39 payload, test 20/20) |
| Ứng dụng IoT | `nova-iot` (`tools/iot/`, cài `/usr/bin/nova-iot`): kết nối ESP32 / ESP32-S3 / ESP32-C6 qua Wi-Fi (UDP discovery + TCP console :4210), Bluetooth (SPP RFCOMM + BLE GATT FFE0) và USB Type-C (`ttyACM`/`ttyUSB`, reset DTR/RTS); giao thức NovaIoT/1, lưu `/opt/state/iot_devices` + `iot_settings`; shell có tile **IoT** (icon `sensors`), launch `/usr/bin/nova-iot`; ảnh `out/boot-novalinux.img` build 16:29 18/12 đã chứa binary `db314f3c…`; đã hot-swap `/usr/bin/nova-iot` lên máy và mở được (sửa lỗi “IoT: không mở được” do shell mới được hot-swap mà thiếu binary — xem `CHANGELOG/2026-12-18.md` 17:10); **chưa flash** boot (rootfs là initramfs nên reboot sẽ mất binary hot-swap), BT bị chặn (`hci0` WCN3990), USB cần host/OTG + config kernel — xem `docs/iot.md` |
| Nova AI | App `nova-ai` (`tools/nova-ai/`, `/usr/bin/nova-ai`) + MCP server `nova-mcp` (`/usr/bin/nova-mcp`): chatbox trên model GGUF cục bộ `/opt/model/DeepSeek-V4-Pro-Qwen3.5-4B-UNCENSORED-heretic.Q2_K.gguf` qua `llama-server` 127.0.0.1:8080 (`-c 4096 -t 6 -np 1`); AI Agent định tuyến tất định (`ai_intent.c` — pin, Wi-Fi, BT, USB, IoT, tệp, cài đặt, `exec`/`write_file` có sheet xác nhận) rồi mới tới chat llama-server (3 lần thử + fallback); MCP JSON-RPC 2.0 (stdio/HTTP `127.0.0.1:7331`, 13 công cụ); shell tile **Nova AI** (icon `ai`, 22 icon), Control Center nhãn **Nova AI**; đã hot-swap + test UI trên máy (chat, công cụ, xác nhận cho phép/huỷ, dừng, bàn phím Telex, cuộn); mở được từ tile Home trang 2 (tâm ≈ 420,290) và tile **Nova AI** Control Center (663,1677) với shell zig `88a3c2a1…` (builtin `ai`); **chưa rebuild rootfs/flash** — xem `docs/nova-ai.md` |








## Home Indicator dùng chung + safe area + vuốt ngang chuyển app (2026-12-18 23:08 UTC+7)

- **Thư viện `.vqe` mới:** `org.novalinux.home-indicator` (`novalinux-home-indicator-0.1.0.vqe`, `tools/ui-kit/nova-home-indicator.h/.c`, `lib/libnova-home-indicator.a`), nằm trong bundle `org.novalinux.osui`; tài liệu `docs/home-indicator.md`.
- **Hình ảnh mặc định:** pill 134×5 dp bo tròn, cách đáy 8 dp, tự chọn màu sáng/tối theo độ sáng nền (`nv_hi_draw_fb`), vẽ trong `nv_present()` của `nova-ui` trước volume HUD → mọi app dùng nova-ui (Files, Music, Camera, Wallpaper, Browser C/Rust, Video, Livewall, QEAF runtime) và mọi frame VQE shell/Home/Recents/Control/Settings đều có Home Indicator; bỏ bản vẽ trùng ở Browser C và pill thủ công ở Control Center.
- **Safe area:** `nv_hi_default_safe_bottom()` = 24 dp (72 px @1080×2340), `nv_hi_default_content_bottom()` = H − inset; Files nâng bottom nav lên trên safe area, Camera chừa 24 dp, Wallpaper/Browser chừa gesture strip, QEAF runtime thu letterbox canvas (cả `qeaf-run.c` và `qeaf_host.c`) lên trên dải an toàn, Rust browser cộng `safe_bottom()` vào toolbar đáy; API mở cho mọi app/developer.
- **Input arbitration:** máy trạng thái `nv_hi_gesture_t` (gesture inset 57 dp, touch slop 10 dp, commit 87 dp, giữ 350 ms, vuốt ngang 36 dp) được `NovaGesture` dùng cho `NG_ZONE_BOTTOM`: vuốt lên nhanh → Home, giữ → Recents (live), vuốt ngang thanh → `NG_PREV_APP`/`NG_NEXT_APP`; khi đã claim thì list/scroll bên trong không nhận delta; ngoài dải đáy luôn thuộc app; tôn trọng `gesture.conf` `commit_px`/`hold_ms`.
- **Vuốt ngang chuyển app:** `nova-ui` thêm `NV_GESTURE_APP_PREV/NEXT`; Files/Music/Camera/Wallpaper/Browser C, Rust Browser/Music/Video và QEAF runtime ghi `/opt/state/after_app` `prev`/`next` rồi suspend; `shell_core.c` chọn app kế cận trong `recent_ids` (bỏ qua app hiện tại, vòng danh sách) và resume với `shell_launch_no_anim`; trong Recent Apps vuốt ngang thanh đổi trang thẻ.
- **Kiểm chứng:** `HOME_INDICATOR_TEST_PASS` (geometry dp/xoay, XRGB/RGB565, auto contrast, claim/slop/axis, Home/Recents live, NEXT/PREV, cancel/diagonal, disable, override); `test_gesture` **ALL TESTS PASSED** (thêm 2 ca vuốt ngang thanh đáy); `SCROLL_TEST_PASS`; chạy binary aarch64 thật trên máy → `HOME_INDICATOR_TEST_PASS`; `tools/shell/preview.sh` và `tools/files/preview.sh` rc=0, ảnh `out/vqg-demo/shell-{home,control,recents}-hi-final.png` hiển thị pill; VQEAFEngine **20/20 OK** (pack 41 gói, bundle chính 39 payload); `make_rootfs.sh`/`build_boot.sh`/`make_recovery.sh` rc=0; `tools/qeaf/build.sh` rc=0.
- **Thiết bị (hot-swap atomic, không kill app):** nạp đủ 11 `.vqe` + `installed.json 0e8b58f2…` + `SHA256SUMS.txt c581cb11…` (`home-indicator 2caf3a59…`, `gesture 6736a88a…`, `ui 53c1810c…`, `osui 07a4d7a4…`) và 14 binary (`nova-shell f9e2cc95…`, `nova-browser 1a223b7a…`, `nova-files a1d0d7d9…`, `nova-music 1cc651c2…`, `nova-camera d9f76147…`, `nova-wallpaper 7cda71e8…`, `nova-browser-c 048f89e1…`, `nova-music-player ff82522c…`, `nova-video-bin b92be4af…`, `qeaf-run 69dc1482…`, calendar/gallery/weather/ai); shell pid 12523 vẫn giữ inode cũ tới restart/reboot.
- **Chưa flash:** boot `371e57ebc974aece1d35b64d2ca6df9b28432ccc0d54d9c96e2de39186e08c67` (47.017.984 B; initramfs `56c7f221ff569301891055b7a58cd3f8ab49e0b0ca882adff9e38e958cd13f73`, 27.447.495 B), recovery `bd55573358a29394c6121c6fbf36616791bf44aa42f7cb6e4f119038ceec11c0` (24.584.192 B). Cần xác nhận mới để flash cặp ảnh này. Không commit/push.

## Sửa lỗi font tiếng Việt ở màn hình Recent (2026-12-18 22:02 UTC+7)

- **Nguyên nhân:** `vq_build_recents()` trong `tools/shell-vq/screens_home.c` chứa 7 chuỗi tiếng Việt bị lưu sai mã hóa (Latin-1/byte `?`, ví dụ `?ng d?ng g?n d\xe2y`, `G?n d\xe2y`, `\xd0ang ch?y`, `\xd0\xf3ng t?t c?`, ký tự đóng `\xd7`) — không phải UTF-8 nên `vqe__utf8_decode()` không tìm thấy glyph và hiển thị `?ng d?ng g?n dÔy`, `G?n dÔy`, `?` ở nút đóng.
- **Sửa:** chuẩn hóa toàn bộ các chuỗi Recent sang UTF-8 đúng: tiêu đề **“Ứng dụng gần đây”**, RAM **“RAM trống %d%% · %ld MB”**, rỗng **“Chưa có ứng dụng nào được mở”**, trạng thái thẻ **“Đang chạy”** / **“Gần đây”**, nút đóng **“×”**, nút cuối **“Đóng tất cả”**; xác nhận `screens_home.c` là UTF-8 hợp lệ (`file`: Unicode text, UTF-8 text).
- **Kiểm chứng:** `bash tools/shell/preview.sh` rc=0; `out/vqg-demo/shell-recents-fixed.png` hiển thị đúng dấu tiếng Việt ở tiêu đề, nhãn thẻ và nút Đóng tất cả, nút × đúng glyph (bản trước: `out/vqg-demo/shell-recents-before.png`). Build lại `make_rootfs.sh` rc=0, `build_boot.sh` rc=0, `make_recovery.sh` rc=0.
- **Thiết bị:** hot-swap atomic `/usr/bin/nova-shell 06b084923748b4310c9ec75b709c9753f7f418b7e11523e02d70763af4e2066b`; shell chạy trong RAM giữ inode cũ tới restart/reboot.
- **Chưa flash:** boot `bd60cc5a2afa389061d8a4b3fe7f740952f195e99cc9ffabb495decf5be5996b` (46.960.640 B; initramfs `d5386839…`), recovery `8343896e2781517e76cbe130c25af0bec5ab6bdf970699cbac93ba72af622800` (24.584.192 B). Cần xác nhận mới để flash cặp ảnh này. Không commit/push.

## Màn hình khởi động `nova-boot`: logo Ubuntu lớn, log nhỏ, trạng thái Di động/Wi-Fi/Driver–Firmware (2026-12-18 21:47 UTC+7)

- **Màn hình khởi động mới:** `tools/bootui/nova-boot.c` chạy nền ngay đầu `/init` (trước VQE shell), vẽ trực tiếp DRM/KMS dumb buffer (fallback `/dev/fb0`, hỗ trợ RGB565): logo chữ **NovaLinux** cỡ lớn (67 dp) dùng font **Ubuntu** (`tools/bootui/fonts/Ubuntu.ttf`, Ubuntu Font Licence 1.0) + fallback từng glyph sang `Roboto.ttf` cho các dấu tiếng Việt dựng sẵn mà bản Ubuntu thiếu; phụ đề, spinner 12 chấm, 3 khối trạng thái lớn có icon vector:
  - **Di động** (4 vạch sóng) — `Đang dò` / `Sẵn sàng` / `Không có modem`.
  - **Wi-Fi** (3 vòng cung + điểm) — `Đang kết nối` / `Đã kết nối` / `Không khả dụng`.
  - **Driver / Firmware** (chip IC) — `Đang nạp` / `Sẵn sàng` / `Thiếu firmware`.
  Màu cam `#E95420` (đang xử lý, pulse), xanh `#3DDC84` (ok), đỏ `#FF5A52` (thiếu/lỗi).
- **Log chữ nhỏ:** 9.2 dp, 5 dòng gần nhất từ `/run/boot-log`, dòng mới nhất sáng + chấm cam, dòng cũ mờ, rút gọn `...`; thanh tiến trình vô định + footer.
- **Giao thức `/init`:** tạo `/run/boot-log`, `/run/boot-st.{mobile,wifi,fw}`, chạy `/usr/bin/nova-boot` sau khi mount `/run`; ghi log/trạng thái theo bước (hệ thống tệp ảo, USB gadget/RNDIS, userdata `/opt`, preload, firmware modem/Bluetooth, Wi-Fi, ADSP, giao diện). `wifi-up.sh` ghi `ok`/`warn` cho Wi-Fi khi `wlan0` xuất hiện. Trước khi mở shell: chép log → `/opt/state/boot.log`, `touch /run/boot-ready`, chờ `nova-boot` thoát (watchdog 3 s) để nhả DRM master.
- **Build/docs:** `make_rootfs.sh` chép `Ubuntu.ttf` + license vào `/usr/share/fonts`, `/usr/share/doc/nova`, biên dịch tĩnh `/usr/bin/nova-boot` (fallback font `/usr/share/fonts/Roboto.ttf`), kiểm tra hiện diện; thêm `docs/boot-screen.md`, cập nhật `docs/README.md`, `docs/novalinux.md`; script preview `tools/bootui/preview.sh`.
- **Kiểm chứng:** `sh -n` cho `init`/`wifi-up.sh` OK; `bash tools/bootui/preview.sh` rc=0 → `out/bootui/boot-loading.png`, `boot-ready.png`; chạy binary aarch64 thật trên máy với `--preview` (không mở DRM) → ảnh `out/bootui/boot-device.png` đúng bố cục/tiếng Việt; build `make_rootfs.sh` rc=0 (initramfs 27.393.638 B), `build_boot.sh` rc=0, `make_recovery.sh` rc=0 (retry 1 do curl flake); VQEAFEngine packages không đổi (**19/19** trước đó).
- **Khôi phục sự cố song song:** trong phiên, 3 tệp shell (`screens_chrome.c`, `screens_system.c`, `shell_core.c`) bị tiến trình khác ghi đè về bản cũ lúc 14:12/14:28; đã khôi phục từ WorkBuddy file-history (`e64df69f@v11`, `53b88032@v6`, `e49f8a40@v9`) + áp lại thay đổi widget Hình nền, kiểm tra lại `WALLPAPER_WIDGET_TEST_PASS fails=0`, `CC_HOST_TEST_PASS fails=0`, `preview.sh` rc=0 trước khi build cuối.
- **Thiết bị:** đã upload atomic `/usr/bin/nova-boot 0124fe88…`, `/usr/share/fonts/Ubuntu.ttf 28c4c189…` + license, `/usr/bin/wifi-up.sh fbd0b2f2…`, `/usr/bin/nova-shell 3d38bfaa…` (shell đang chạy giữ inode cũ tới restart/reboot). Màn hình khởi động chỉ hiển thị khi flash boot image mới (rootfs là initramfs).
- **Chưa flash:** boot `5196c92b5b6c659da7846c1d5dbd4a70a8d6d8c1bdc5073e5e7ed304a418e08a` (46.960.640 B; initramfs `b91aa736d065989090c5f90d7c86ec39c300a44dfc07b0e30a5435da4a41aaaf`), recovery `e17323ed07d130966349d41aa784056dacc01a044ccdfc1a5a0d784fee67cb02` (24.584.192 B). Cần xác nhận mới để flash cặp ảnh này. Không commit/push.

## Nova AI — chatbox, AI Agent và MCP trên model cục bộ (2026-12-18 21:50 UTC+7)

- **Ứng dụng `nova-ai`** (`tools/nova-ai/`, `/usr/bin/nova-ai`, C tĩnh aarch64, `nova-ui` + `nova-kb` Telex): chatbox tiếng Việt trên model có sẵn `DeepSeek-V4-Pro-Qwen3.5-4B-UNCENSORED-heretic.Q2_K.gguf` (~1,96 GB, `/opt/model`, `llama-server` 127.0.0.1:8080 `-c 4096 -t 6 -np 1`). App bar có pill **Agent** (`/opt/state/ai_agent`) và nút xoá; màn chào với chip gợi ý; bong bóng người dùng/trợ lý, thẻ công cụ (chờ/xong/lỗi/huỷ), sheet xác nhận **Cho phép**/**Huỷ** cho `exec`/`write_file`; nút **Gửi**/**Dừng** (huỷ giữa lượt, ghi chú “Đã dừng tạo câu trả lời.”).
- **AI Agent:** `ai_agent.c` thử router tất định `ai_intent.c` trước (pin, Wi-Fi, Bluetooth, USB, IoT, tệp, cài đặt, ứng dụng, ngày giờ, `exec`/`write_file`); khớp → chạy công cụ qua MCP (`nova-mcp`) hoặc cục bộ rồi ghép câu trả lời; không khớp → chat `llama-server` với 3 lần thử đổi style, lọc `reply_is_good()` và câu trả lời dự phòng. `ai_intent.c` chuẩn hoá thêm dấu câu/gạch nối thành khoảng trắng (sửa “Mạng Wi-Fi thế nào?” không còn rơi sang LLM).
- **MCP `nova-mcp`:** JSON-RPC 2.0 (`initialize`, `tools/list`, `tools/call`, `ping`) qua stdio hoặc HTTP `--listen 127.0.0.1:7331 --daemon` (kèm `--list-tools`, `--call NAME [ARGS]`), phơi 13 công cụ trong `ai_tools.c` (battery, device_info, wifi_status, bluetooth_status, usb_devices, list_dir, read_file, write_file*, exec*, apps, settings, iot_devices, datetime; *cần xác nhận trong app). Lõi `ai_mcp.c` dùng chung với app.
- **Tích hợp shell/rootfs:** `shell_core.c` thêm builtin `ai` **Nova AI** → `/usr/bin/nova-ai`; `screens_chrome.c` `A_ASSIST` mở `ai` (dự phòng `assistant`); `screens_system.c` Control Center đổi nhãn **Nova AI**; `shell_icons.c` alias `ai`; icon tile pastel mint `ai` trong VPEPixel (`make_nova_app_icons.py ai`) → `nova_app_icons.h` (22 icon); `build/make_rootfs.sh` + `tools/build-ui.sh` thêm khối build `nova-ai`/`nova-mcp`; `rootfs-overlay/init` chạy `llama-server -c 4096 -t 6 -np 1` (bật mặc định, tắt bằng `/opt/state/ai_disabled` thay cho `ai_enabled`) và `nova-mcp --listen 127.0.0.1:7331 --daemon`.
- **Kiểm chứng:** router host (`test_route2`, câu hỏi từ tệp UTF-8) đúng mọi route; trên máy thật (hot-swap `nova-ai 0c99edbf…`, `nova-mcp 1155260b…`) đã thử: chip pin → `battery`; Wi-Fi → `wifi_status` (MCP 555 ms) trả SSID/IP; IoT → `iot_devices`; `exec` cho phép → `hi` + `[Mã thoát: 0]`, huỷ → “Đã huỷ: bạn không cho phép chạy công cụ exec.”; chat tự do hiện “Đang suy nghĩ…”/stream/nút Dừng đỏ và dừng đúng; pill Agent, xoá hội thoại, bàn phím Telex gõ `pin` → gửi, hội thoại dài tự cuộn/cuộn lại. 4 tệp shell đã sửa compile OK với zig (`aarch64-linux-musl`).
- **Chưa rebuild rootfs/flash:** nhánh `build/make_rootfs.sh`, `tools/build-ui.sh`, `rootfs-overlay/init` mới được vá và `bash -n` OK, chưa chạy `make_rootfs.sh`/`build_boot.sh`; máy đang chạy binary hot-swap trong RAM (mất sau reboot). Chi tiết: `docs/nova-ai.md`, `CHANGELOG/2026-12-18.md` 21:50. Không commit/push.

## Widget Hình nền & đồng bộ ứng dụng Wallpaper (2026-12-18 20:52 UTC+7)

- **Widget Hình nền:** thêm mục `Hình nền` vào *Tiện ích* (lưu `/opt/state/home_w_wallpaper`, mặc định tắt); thẻ 118 dp ở đầu trang 1 hiển thị preview cover-crop của hình nền home đang dùng (cập nhật cả khung hình nền động), nhãn `Ảnh tĩnh`/`Ảnh động`/`Video động`/`Video tĩnh`/`Mặc định` và tên tệp nguồn đọc từ `/opt/state/wallpaper_home.info`; chạm widget mở `/usr/bin/nova-wallpaper` (`A_WALLPAPER_EDIT`).
- **Đồng bộ Wallpaper:** nút *Sửa hình nền* trong menu nhấn giữ trang chính chuyển sang mở ứng dụng Wallpaper (bỏ `vq_wall_cycle()` cũ chép `/opt/wallpapers/*.jpg` không cập nhật metadata/xoá gói động). Thêm `vq_wallpaper_poll()` kiểm tra inode/mtime/size các tệp home/lock (tối đa mỗi 500 ms khi ở Home/Lock) để `shell_wallpaper_reload()` + `home_bg_invalidate()`; cache preview khoá theo `shell_wallpaper_generation()`/nguồn nên app và widget luôn khớp (metadata đọc lại mỗi lần dựng trang).
- **Đóng gói / docs:** cập nhật `docs/wallpaper.md`, `docs/ui.md` §15.29; shell-only C (không đổi API `.vqe`), nhưng docs/ui.md được đóng trong package UI nên `ui`/`osui` đổi hash; mirror VQEAFEngine sync + **19/19** test OK.
- **Kiểm chứng:** host smoke `SHELL_SCREEN=home SHELL_WALL_TEST=1` → **`WALLPAPER_WIDGET_TEST_PASS fails=0`** (bật/tắt ghi state, model Home tính widget, action đặt `pending_launch` tới app `wallpaper`, đổi metadata làm tăng generation); `bash tools/shell/preview.sh` rc=0; ảnh `out/vqg-demo/shell-home-wallpaper.png` (widget preview + nhãn `Ảnh tĩnh` + tên tệp) và `shell-widgets.png` (mục *Hình nền* trong *Tiện ích*) đúng.
- **Hot-swap thiết bị (atomic, không kill app):** đã nạp đủ 10 `.vqe` + `installed.json` + `SHA256SUMS.txt` (máy vừa reboot về baseline cũ 8 gói) và `/usr/bin/nova-shell c6b456b8…`; `ui 6cb4eaae…`, `osui 44497b27…`, `scrolling 4b900700…`.
- **Chưa flash:** boot `178e6f7b9b620b53ffa2ff254d42c15f103fb8ad875d3802c699b4e08d2636d5` (46.432.256 B, initramfs `530d8714…`), recovery `262a5ada612cb703f0b7a0f0682bcd35e48f84496c2dcfb8ba7170bcf8309100` (24.584.192 B). Máy đang có tiến trình người dùng `nova-ai` giữ `/dev/dri/card0` nên shell respawn báo `display init failed` cho tới khi app đó nhả DRM/reboot; chưa thao tác vuốt trực tiếp trên máy. Cần xác nhận mới để flash cặp ảnh này. Không commit/push.

## Thư viện cuộn màn hình dùng chung `org.novalinux.scrolling` (2026-12-18 20:25 UTC+7)

- **Thư viện:** `tools/ui-kit/nova-scroll.h/.c` (C thuần, không phụ thuộc DRM/UI/`libm`) + `tools/ui-kit/test_scroll.c`; package `novalinux-scrolling-0.1.0.vqe` (`lib/libnova-scroll.a`, 6 entries) trong bundle `org.novalinux.osui`; tài liệu `docs/scrolling.md` (API + bảng lỗi thường gặp), `docs/ui.md` §15.28, `docs/os-libraries.md`.
- **Input & Gesture:** touch slop + khóa trục (`AUTO`/`VERTICAL`/`HORIZONTAL`, trục sai `REJECTED`); cộng dồn delta tương đối từng sự kiện, clamp `[min_offset,max_offset]`; `touch_down()` hủy fling/bounce tức thì, giữ nguyên offset (không snapback); `nv_scroll_set_guard()`/`nv_scroll_claim()` phân xử mép hệ thống; `nv_scroll_set_parent()` nested child→parent chuyển phần dư; `nv_scroll_anchor_save()` + `nv_scroll_reflow()` giữ anchor khi nội dung đổi/xoay.
- **Vật lý & nhịp dựng hình:** mẫu vận tốc 8 điểm gần nhất (≤120 ms, bỏ qua nếu dừng >80 ms), fling giảm tốc hàm mũ tích phân chính xác với phần lẻ Q8 (60 vs 120 Hz lệch <2 px); biên clamp cứng (`bounce=0`) hoặc lò xo overscroll tới hạn (`bounce=1`, cao su `max_overscroll`); `tick(dt_ms)` clamp `max_frame_dt_ms`; `nv_scroll_work_allowed()` báo lúc được làm việc nặng; `nv_scroll_pacer_*` VSync 60/120 Hz cadence cố định; `nv_scroll_visible_range_uniform/var()` + `nv_scroll_recycled_slot()` culling/tái sử dụng view.
- **Tích hợp shell:** `org.novalinux.ui` thêm `NV_EV_DOWN 10` + `nv_capture_down_event(int)` phát tại `SYN_REPORT` đầu tiên trong vùng capture (mặc định tắt); `nova-shell-vq.c` dùng `nv_scroll_t` cho Apps/Settings (`touch_slop=SDP(8)`, `bounce=0`, 60 Hz): DOWN hủy fling ngay + chặn tap oan, DRAG delta, DROP nhả/tick fling, đổi màn hình reset.
- **Đóng gói / build:** `vqe_os.py` 9 component + bundle; link `libnova-scroll.a` trong `make_rootfs.sh`, `tools/qeaf/build.sh`, `tools/browser-rs/crates/browser-ui/build.rs`; sync mirror VQEAFEngine + simulator `nova-scroll.h`; VQEAFEngine **19/19 OK**.
- **Kiểm chứng:** host unit test `SCROLL_TEST_PASS`; binary static aarch64 chạy trên máy thật (`/tmp/test_scroll_a64`) → `SCROLL_TEST_PASS`; `bash tools/shell/preview.sh` rc=0; `make_rootfs.sh` rc=0 (pack 10 gói, resolve 9); `build_boot.sh` + `make_recovery.sh` rc=0.
- **Hot-swap thiết bị atomic (không kill app):** `/usr/bin/nova-shell c1dc7217…`, `novalinux-scrolling-0.1.0.vqe 4b900700…`, `novalinux-ui-0.1.0.vqe a86ee5c7…`, `novalinux-osui-0.1.0.vqe 149e6334…`, `installed.json a5894696…`, 10 `.vqe`; shell pid 14322 vẫn giữ inode cũ.
- **Chưa flash:** boot `c3bc45662d61071bbd2ca25d1a73110dec1301d94d4f47aa4644dcd9cbf3272d` (46.428.160 B, initramfs `51dac83a…`), recovery `efe2f34a14d6f9b6cf263ada57d9e3761a46a4f110f9f2123382bdc3dee0954a` (24.584.192 B); chi tiết `CHANGELOG/2026-12-18.md` 20:25. Cần xác nhận mới để flash cặp ảnh này; rootfs initramfs nên hot-swap mất sau reboot nếu chưa flash. Không commit/push.

## Ghim ứng dụng vào Dock / kéo thả icon xuống Dock (2026-12-18 19:40 UTC+7)

- **Cơ chế:** Dock 4 khe cố định (`dock_idx[4]`, lưu theo `dock_index`), app trong Dock không còn nằm trùng trên lưới Home. Long-press + kéo icon có lớp nổi; vùng thả `dock_top - 8dp` tính khe theo x; preview `home_drag_dock_preview[4]` hiện placeholder accent và reflow.
- **Quy tắc:** Dock còn khe trống → khe trống gần đích dịch về vị trí thả, các icon giữa dịch 1 khe; Dock đầy 4/4 + app lưới vào → thay thế/hoán đổi, icon Dock bị thay về ô lưới cũ của app kéo (rút khỏi thư mục nếu có), không vượt quá 4; kéo trong Dock đổi thứ tự; kéo Dock ra ô lưới trống → rời Dock, ra ô có app → hoán đổi; ô thư mục/ngoài lưới → huỷ.
- **Bền vững:** `/opt/state/home_dock` 4 dòng id (dòng trống = khe trống), ghi `.tmp`+fsync+rename; `shell_scan_apps()` load theo id; mặc định browser/camera/files/settings nếu thiếu file; `home_layout_update_for_dock()` cập nhật lưới atomic cùng dock.
- **Kiểm chứng:** host `SHELL_DOCK_TEST=1` → `HOME_DOCK_TEST_PASS fails=0` (swap Dock đầy, reorder, kéo Dock ra lưới, insertion khe trống, reload id); `preview.sh` rc=0, ảnh Home xác nhận Dock tách khỏi lưới; VQEAFEngine **19/19**; rootfs/boot/recovery rc=0; hot-swap `/usr/bin/nova-shell de51c83c…`, `ui 3d840d93…`, `osui 0c91cb2e…`.
- **Chưa flash:** boot `bc5960cb0b38a72c78f52af521832b554398693aedcdb9d4faea611e5859923e` (46.358.528 B, initramfs `7ed06656…`), recovery `058e696ec0852b0b5807561353c79e45d14983d48b1e3e5ced7157f3e9a6e86f` (24.584.192 B); chi tiết `CHANGELOG/2026-12-18.md` 19:40, `docs/ui.md` §15.27. Cần restart shell/reboot/flash và xác nhận flash. Không commit/push.

## Sửa icon metadata & tăng cỡ chữ màn hình cài đặt ứng dụng trong Tệp (2026-12-18 18:55 UTC+7)

- **Icon metadata:** màn hình `M_INSTALL` của `nova-files` đọc trường `"icon"` trong `manifest.json` của gói (`assets/icon.rgba` 64×64 BGRA, hỗ trợ cả PNG fallback; `.vqea` đọc `manifest.vqea.json` → payload `.qeapp`), giải mã BGRA→RGBA và alpha-blend lên framebuffer 32-bit/RGB565 (`draw_rgba_fit`) cho cả trạng thái xác nhận/đang cài/đã cài/lỗi — thay cho chữ cái đầu/“OK”/“!” cũ. Thumbnail `.qeapp/.vqea` trong danh sách Tệp cũng đúng màu + trong suốt; `shell_core.c` sửa chiều BGRA→RGBA khi nạp icon app đã cài.
- **Chữ lớn hơn:** tiêu đề `s=5`, tên app/phiên bản/dung lượng/loại/tiến trình/checklist/nút `s=4`, chữ ký/nhà phát triển/quyền `s=3`; card `dp(78)`, nút `dp(52)`, giãn dòng tương ứng; `inst_rects()` cập nhật vùng chạm.
- **Kiểm chứng:** `bash tools/files/preview.sh` rc=0; ảnh `out/files-preview/files_install{,_ok,_error,_vqea}.png` hiển thị icon VQEAF Store/Hello QEAF đúng màu, không lệch kênh, chữ lớn không tràn; so byte icon `icon.rgba` với `icon.png` khớp BGRA (diff 0.0); VQEAFEngine **18/18**; rootfs/boot/recovery rc=0; hot-swap `nova-files ef7559f1…`, `nova-shell 129506b8…`, `ui 3198f207…`, `osui af372e0c…` lên máy (không kill app).
- **Chưa flash:** boot `fe1738747528e1136198140cb98e5ebcc2ae1097f8cef384d7b1d788637bccf1` (46.350.336 B), recovery `1198c156d18b80b21dfb2ff88a264def9781e57b6adcb94c098c0c219cf8c01b` (24.584.192 B); chi tiết `CHANGELOG/2026-12-18.md` 18:55, `docs/downloads.md`. Cần mở lại Tệp để nhận binary mới; shell mới cần restart/reboot/flash; chưa test bấm trực tiếp trên máy do phiên người dùng đang mở. Không commit/push.

## Icon nova-iot vẽ lại trong VPEPixel theo phong cách tile pastel glossy (2026-12-18 17:46 UTC+7)

- **Nguồn:** `D:/desktop-webapps/VPEPixel/tools/make_nova_app_icons.py` thêm
  `icon_iot()`: tile squircle pastel aqua `(228,252,252) → (192,242,244) →
  (158,228,236)`, glyph bóng teal → cyan gồm chip IC bo góc có 3 chân mỗi
  bên, cửa sổ lõm bo góc ở giữa, bướu phát sóng trên đỉnh và 2 vòng cung
  không dây đồng tâm — cùng bộ `tile_bg()/finish()` với 20 icon launcher,
  vẽ ở 512 px (4× supersample), LANCZOS về 128 px, lưu VPE565 qua
  `vpx_editor.vpe.save_vpe` (khoá trong suốt `0xFFFF`).
- **Sản phẩm VPEPixel:** `Documents/VPE Pixel/tile/nova_apps/iot_128.vpe`
  (128×128, 32 784 B, sha256
  `a3fc9ed4c589e8c19b2d528e653889415296e467d78b5b6892094379fc1e4003`,
  12 478 pixel đục / 3 906 pixel khoá `0xFFFF`),
  `exports/nova_apps/iot.png`, `exports/nova_apps/_sheet.png` (21 ô).
- **LinuxViolet:** `tools/launcher/gen_color_icons.py` thêm `"iot"` vào
  `NAMES` → `tools/launcher/icons/nova_app_icons.h` sinh lại 21 icon
  (2 898 432 B, mục `{ "iot", ac_iot }`, 16 384 từ RGB565 khớp byte với
  `.vpe`). `shell_core.c` `builtin_tile_icon()` đã tra `nova_app_icons[]`
  theo id nên builtin `iot` nhận tile mới ở lưới trang chủ / ngăn ứng dụng
  / thẻ đa nhiệm mà không cần sửa code shell; glyph Material `sensors`
  (`0xE51E`) trong `shell_icons.c` giữ làm fallback.
- **Docs:** `docs/iot.md` (mục hiển thị + đăng ký icon), `docs/ui.md`
  (21 icon thay vì 20).
- **Còn lại:** chưa build lại `/usr/bin/nova-shell` (phiên Windows không có
  toolchain aarch64; WSL bị chặn) nên máy vẫn hiển thị glyph `sensors` cho
  tới khi build rootfs + flash trong WSL; thử build host preview bằng MinGW
  gcc thì thiếu header POSIX (`sys/reboot.h`, `mkdir` 2 tham số…) nên dừng
  và đã xoá `tmp/host-iot`.
- **Sự cố định dạng:** `CHANGELOG.md` và `CHANGELOG/2026-12-18.md` bị cắt về
  0 B lúc 17:31:26 (cùng mốc thời gian, ngoài thao tác của agent) → khôi
  phục nguyên vẹn từ file-history `0f482dcd9a653257@v6` (65 066 B) và
  `7c61282ad54284ee@v6` (108 806 B, còn đủ mục 17:28); nội dung mới thêm
  sau bản khôi phục.


## Control Center: tab âm lượng Material Icons + chỉnh bố cục tính năng kéo thả đa trang (2026-12-18 17:55 UTC+7)

- **Tab menu âm lượng:** 4 chip Nhạc/Chuông/Báo thức/Gọi dùng đúng bộ icon Google Material Icons như HUD (`E405/E7F4/E855/E61D`); portrait đặt dưới slider âm lượng, landscape đặt gọn ở header (phải ngày, trước gear/Xong) nên xoay không tràn.
- **Bố cục tính năng sửa được:** 10 tính năng Control Center (Wi-Fi, Bluetooth, Đèn pin, Giao diện, Xoay, Khóa, Trợ lý, Gần đây, Cài đặt, Nguồn) thành lưới icon kiểu app 4×3 nhiều trang (tối đa 8). Nhấn giữ → Jiggle/Edit mode + pill **Xong**; kéo thả cùng trang (dồn/chèn ô như Home), khác trang (hoán đổi), kéo tới mép trái/phải giữ 450 ms để lật/tạo trang; vuốt ngang chuyển trang; chạm Xong/ngoài lưới để thoát; lưu `/opt/state/cc_layout` (`page row col key`, ghi nguyên tử `.tmp`+fsync+rename).
- **Input:** `org.novalinux.ui` thêm `nv_capture_long_press(int)` để `nv_poll` phát `NV_EV_LONG` khi giữ yên trong vùng capture (chỉ bật ở Control Center), kể cả nhả không di chuyển trả `NV_EV_DROP`; shell xử lý press/drag/drop/page-swipe và tick jiggle/edge 20 ms; `state` debug thêm `cc grid=… page=… pages=… edit=…`.
- **Kiểm chứng:** host preview portrait/landscape/edit đúng (`out/vqg-demo/shell-control*.png`); `SHELL_CC_TEST=1` state-machine smoke → **`CC_HOST_TEST_PASS fails=0`** (same-page wifi 0→5, cross-page lock → `1 0 0 lock`); VQEAFEngine **17/17**; rootfs/boot/recovery rc=0. Hot-swap `/usr/bin/nova-shell 1e7af6dc…`, apps/qeaf-run, 9 `.vqe` + `installed.json` lên máy, state người dùng giữ nguyên, shell cũ 14322 chưa nạp binary mới.
- **Chưa flash:** boot `2493421fbbfddab715fd18759e7332efee0063a670610fb95fad2e12dc957872` (46.350.336 B, initramfs `03a9edc2…`), recovery `3ede15f474cae92380acecd4a1e6f67455a8848da07ca74d5b91645899b542ff` (24.584.192 B); gói `ui 4b730ded…`, `osui 0b3308e9…`; chi tiết: `CHANGELOG/2026-12-18.md` mục 17:55 và `docs/ui.md` §15.26. Cần xác nhận mới flash; chưa test tương tác trực tiếp trên shell mới do phiên người dùng đang chạy. Không commit/push.

## VQEAFStore là ứng dụng hệ thống của OS — tự chữa metadata preload (2026-12-18 17:28 UTC+7)

- **Bối cảnh:** người dùng chốt `VQEAFEngine/examples/VQEAFStore` (`org.vqeaf.store` 1.0.0, arm64, ABI v9) là ứng dụng hệ thống cho OS. Gói đã nằm sẵn trong ảnh (`rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp`, sha256 `6f0fd790…`), shell coi là app hệ thống qua marker `/opt/state/preload/org.vqeaf.store`; nhưng trên máy `/opt/apps/org.vqeaf.store/.qeaf-install` vẫn từ bản cài tay cũ (`installer=files`, **thiếu `system=1`**) và `qeaf-preload` bỏ qua khi đúng version nên không sửa metadata.
- **Sửa `qeaf-preload`** (`rootfs-overlay/usr/bin/qeaf-preload`, sha256 `9c9950cb…`): đúng version nhưng thiếu `system=1` → in `missing system metadata, refreshing from image` rồi cài lại từ ảnh qua `QEAF_INSTALLER=preload` (ghi `installer=preload` + `system=1`); bản đã cài mới hơn thiếu `system=1` → giữ app, bổ sung `system=1`. `tools/qeaf/test-preload.sh` thêm case 9–10 (và case 5 kiểm `system=1` bổ sung) → **10/10 PASS**.
- **Thiết bị:** hot-swap `/usr/bin/qeaf-preload` (sha256 khớp `9c9950cb…`), chạy `/usr/bin/qeaf-preload` → `org.vqeaf.store 1.0.0 installed`; `.qeaf-install` nay `installer=preload`, `system=1`, `package_sha256=6f0fd790…`; `native/arm64/app.qen` `a5dccebc…` không đổi; marker và app giữ nguyên. App đang chạy (pid 871) không bị kill.
- **Docs:** cập nhật `docs/novalinux.md` §4.1, `docs/qeaf.md` §8, chi tiết ở `CHANGELOG/2026-12-18.md` 17:28.
- **Còn lại:** ảnh `out/boot-novalinux.img` (16:35, `a25d95f3…`) vẫn chứa `qeaf-preload` cũ (`c38b5f5f…`); rootfs là initramfs nên script mới chỉ sống trong RAM tới reboot — cần build lại rootfs/boot (WSL) để ảnh mang script tự chữa mới, rồi flash khi người dùng xác nhận (`CHANGELOG/2026-12-18.md`).

## Thư viện `.vqe` âm lượng Nhạc/Video (`org.novalinux.media-volume`) (2026-12-18 16:35 UTC+7)

- **Lỗi:** C `nova-music` không đặt marker Media → phím cứng/CC điều khiển Ring; MP3 Rust dùng `-f` cố định; WAV/Video chỉ dựa softvol dB `SoftMaster` → tăng giảm không đổi khi đang phát.
- **Thư viện mới:** `org.novalinux.media-volume` (`nova-media-volume.h/.c`, `libnova-media-volume.a`, `novalinux-media-volume-0.1.0.vqe`): central Media level, marker active, gain Q15 + ramp PCM S16 (`nv_mvol_process_s16`), PCM `mediaplay` (`plug -> dmixa`) bỏ qua SoftMaster.
- **Tích hợp:** mpg123 remote `VOLUME` live (Rust MP3 + C MP3); WAV C pump 1024-frame qua `aplay -D mediaplay` + library; Rust WAV/video audio hook qua `libvui.a`; browser-ui FFI `media_volume_*`; C app gọi `nv_vol_active/tick` và route đúng Media. Bundle `osui` 8 component → 9 `.vqe`; VQEAFEngine **17/17** (36 gói, bundle chính 34 payload, resolve 34 package).
- **Kiểm chứng:** host + thiết bị **MEDIA_VOLUME_TEST_PASS**; `aplay -D mediaplay` rc=0; `mpg123 -R ... -a mediaplay` với `VOLUME 0/LOAD sample.mp3` rc=0, `@V 0%`; build rootfs/boot/recovery rc=0; đã hot-swap binary/package/config lên máy, không kill app.
- **Build chưa flash:** boot `a25d95f36ebe4a0aaec7ed79c75d87d73cb74274df0560bb57d44ddf35d6d1c8` (46.366.720 B), recovery `6917e59af79175789e0bd0b7f80b8c7eeac205097fc06745ae739c25677e347d` (24.584.192 B); gói `media-volume 3e0a338c…`, `osui ba0adb47…`, `volume 53e73de6…`. Docs `media-volume.md`, `audio-volume.md`, `audio.md` §9. Chi tiết: `CHANGELOG/2026-12-18.md` mục 16:35. Cần mở lại app Nhạc/Video để nhận binary mới; flash cần xác nhận. Không commit/push.

## HUD âm lượng nổi / Volume Dialog dùng Google Material Icons (2026-12-18 15:55 UTC+7)

- **UI mới (`nova-ui.c`):** làm lại thanh trượt âm lượng nổi dạng pill dọc: badge tròn icon luồng Material, track dọc + fill + thumb tròn, text % trực tiếp, icon `tune` mở dialog, nút mute `volume_off`. Dialog mở rộng: header `graphic_eq` + “Âm lượng” + tên luồng/%, 4 thanh Nhạc/Chuông/Báo thức/Gọi có badge icon `music_note`/`notifications`/`alarm`/`phone_in_talk`, nút `volume_off` “Im lặng” và `do_not_disturb_on` “Không làm phiền” (codepoint E644); xóa glyph vẽ tay. Geometry hit-test/drag cập nhật theo kích thước mới.
- **Kiểm chứng:** harness host render trực tiếp `nova-ui.c` + `MaterialIcons-Regular.ttf` ra `volume-collapsed.ppm`, `volume-expanded.ppm`, `volume-expanded-muted.ppm` — icon Material hiển thị đúng (đã sửa DND E610→E644), màu/active state đúng; `make_rootfs.sh` rc=0, VQEAFEngine **17/17** test, `build_boot.sh`/`make_recovery.sh` rc=0; đã hot-swap binary/package và khởi động lại shell (`nova-shell 2317249d…`).
- **Build chưa flash:** boot `ec6a645295ff418a70afc173feb2f1a2edbb5316bc55bd8e6336a58191037396` (46.342.144 B), recovery `d790d0e812aca844eab1acf993e99cb14cf915106894a9be708d938ce500e682` (24.584.192 B); gói `ui ff6dea9f…`, `osui 4fc5131a…`. Docs `audio-volume.md`, `ui.md` §15.24 cập nhật. Chi tiết: `CHANGELOG/2026-12-18.md` mục 15:55. Không commit/push.

## Sửa đồng bộ âm lượng thời gian thực giữa phím cứng, HUD và Control Center (2026-12-18 15:32 UTC+7)

- **Sửa lỗi:** shell chỉ sync slider mỗi 120 ms khi Control Center mở và mỗi lần nhấn phím fork nhiều `tinymix`; nay `nova-shell-vq.c` tick 20 ms khi CC mở hoặc HUD/volume key active, đọc thẳng `selected`/level central mỗi vòng, ép `nv_volume_set_override(vs)` và gọi `vq_cc_slider_set` + `cc_fast_slider_changed` ngay khi lệch; nhánh debug key cũng cập nhật nhanh. `nv_volume_key` khi nhả chỉ áp mixer cho đúng `vol_hold_stream`.
- **Kiểm chứng máy thật:** tiêm phím cứng thật qua `uinput` (`vkey`) khi Control Center mở: state `call 30→40`, frame PPM trước/sau khác đúng vùng slider **bbox `(408,1383)–(556,1455)`**; đã khôi phục state cũ, xóa vkey/temp, khởi động lại shell sạch (`818378c1…`). Host preview OK; VQEAFEngine **17/17** test; `make_rootfs.sh` + `build_boot.sh` + `make_recovery.sh` rc=0.
- **Build chưa flash:** boot `596b34a058b05e1ced5c44a899cd94d668627a4bc414fa4ce69767bb239c4385` (46.252.032 B), recovery `c7f4754802774921768477857e4e989469134dddd8c0a2fa6225ab000faf7f65` (24.584.192 B); gói `ui 750f30b4…`, `osui bfd2af30…`; binary mới đã hot-swap lên máy. Chi tiết: `CHANGELOG/2026-12-18.md` mục 15:32. Không commit/push.

## Thư viện `.vqe` điều khiển riêng chuông/báo thức (`org.novalinux.alert`) (2026-12-18 14:32 UTC+7)

- **Component mới:** `tools/ui-kit/nova-alert.h/.c` → package `novalinux-alert-0.1.0.vqe` (`org.novalinux.alert`, phụ thuộc `org.novalinux.volume`, `libnova-alert.a`). API phát/dừng/loop/tick, tone dựng sẵn (chime 2.4 s, notify 0.82 s, alarm 1.6 s, urgent 1.2 s) hoặc WAV (aplay) / MP3 (mpg123) qua PCM riêng `ring`/`alarm`; DND chặn chuông (trả `ERR_DND`, tick dừng ring đang phát), báo thức bỏ qua DND/mute; `nv_alert_set_volume` dùng `nv_vol_set_stream_volume()` giữ `selected`, lưu preset mute/DND; lưu sound spec `/opt/state/alert_ring_sound`/`alert_alarm_sound`; marker active cho phím cứng/HUD.
- **Độc lập mixer:** `/etc/asound.conf` thêm PCM softvol `ring` (`RingMaster`) và `alarm` (`AlarmMaster`) trên cùng `dmixa`; `volume-set media/ring/alarm` ghi control riêng và tự tạo control nếu chưa có; `volume-set` không tham số khôi phục cả 3; PA tai nghe cố định 16 (`audio-route`/`volume-set`); `nv_vol_apply_all()` áp 3 luồng độc lập (call chỉ khi active).
- **Đóng gói/đồng bộ:** bundle `osui` 7 component, rootfs 8 `.vqe`, link thêm `libnova-alert.a`; mirror VQEAFEngine 8 gói, simulator thêm `nova-alert.h`, test **16/16** (34 gói, bundle chính 32 payload, resolve 32 package). Docs: `docs/audio-alert.md`, `docs/audio-volume.md`, `docs/audio.md` §8, `docs/ui.md` §15.25, `docs/os-libraries.md`.
- **Kiểm chứng:** host & device `ALERT_TEST_PASS`; mixer độc lập trên máy: ring 40/alarm 80/media 55 tách đúng `RingMaster`/`AlarmMaster`/`SoftMaster`, restore state cũ; WAV tone phát qua `aplay -D ring` rc=0 (volume 0); `make_rootfs.sh` rc=0 (7 packages resolved), `build_boot.sh`/`make_recovery.sh` rc=0; đã hot-swap binary/script/package lên máy, không kill app người dùng, chưa flash.
- **Build:** `out/boot-novalinux.img` (`e996712a…`, 46.264.320 B) + `out/recovery-novalinux.img` (`75277cf5…`, 24.584.192 B) lúc 14:31–14:32 UTC+7, **chưa flash**. Gói: `alert f35d241b…`, `volume e93c4c26…`, `ui 876255da…`, `osui 1f9bf740…`. Chi tiết: `CHANGELOG/2026-12-18.md` mục 14:32. Không commit/push.

## Cơ chế âm lượng trung tâm 4 luồng (Audio/Volume State) (2026-12-18 13:47 UTC+7)

- **Trạng thái trung tâm:** thêm component `tools/ui-kit/nova-volume.h/.c` (package `.vqe` `org.novalinux.volume`, `libnova-volume.a`): `/opt/state/volume_state` + khóa `flock`, 4 luồng `media`/`ring`/`alarm`/`call`, clamp `0..100`, `selected`, `muted`/`dnd`, `mute_prev[]`, `seq` làm sự kiện; mirror đầy đủ file legacy và import thay đổi legacy mới hơn; routing `call_active` → alarm → ring → media → mặc định Ring/Notification; marker `/opt/state/volume_active_<stream>.<pid>` tự dọn pid chết.
- **Điều khiển & HUD:** `nova-ui.c` bắt phím 114/115 cho mọi app (`qeaf-run` xử lý trực tiếp), ±10/nấc, giữ 400 ms/80 ms, áp mixer khi nhả; HUD pill thu gọn + panel 4 thanh Nhạc/Chuông/Báo thức/Gọi, glyph riêng, nút Im lặng (media+ring+call, giữ alarm) và Không làm phiền (ring); slider kéo ghi state liên tục và áp mixer khi thả. Control Center dùng slider cho luồng `selected` + 4 chip chọn luồng (portrait dưới slider; landscape dưới hàng icon trái), override phím cứng khi CC mở; bỏ hẳn applier async/`shell_volume` trùng lặp trong shell.
- **Mixer:** `/usr/bin/volume-set <stream> N` áp `SoftMaster` + `HPHL/HPHR Volume` cho media/ring/alarm, `Voice/Voip Rx Gain` + fallback `SoftMaster`/PA cho call; high-level apply luôn chọn đúng một đường active (Call > Alarm > Ring > Media, mặc định Media) nên không đè master của luồng đang phát. BlueALSA A2DP dùng PCM riêng nên chưa có control mixer chung.
- **Ứng dụng:** `browser-ui` thêm FFI volume stream/set/active; Music player dùng slider OS cho Media, bỏ gain riêng; Music/Video/Browser/QEAF giữ marker Media theo trạng thái phát/foreground và tick HUD.
- **Đóng gói/đồng bộ:** `org.novalinux.ui` phụ thuộc thêm volume; bundle `osui` 6 component; rootfs 7 `.vqe`; mirror VQEAFEngine 7 gói, simulator sync `nova-ui.h` + `nova-volume.h`, test `test_vqe_packages.py` **16/16** (33 gói, bundle chính 31 payload, resolve 31 package). Docs mới `docs/audio-volume.md`, `docs/ui.md` §15.24, `docs/os-libraries.md`.
- **Kiểm chứng:** unit test state/routing/mute/DND PASS; active-apply test host & thiết bị **ACTIVE_APPLY_PASS**; mixer trên máy media/ring/alarm/call đổi đúng `SoftMaster`/`HPHL` và restore; host preview CC 4 chip OK; `make_rootfs.sh`/`build_boot.sh`/`make_recovery.sh` rc=0; `qeaf-run` headless DOOM snapshot OK. Thiết bị có reboot giữa lúc test (mất hot-swap, trả initramfs cũ) → đã hot-swap lại bản cuối, không kill app người dùng.
- **Build:** `out/boot-novalinux.img` (`db04d6f7…`, 46.219.264 B) + `out/recovery-novalinux.img` (`a466b59e…`, 24.584.192 B) lúc 13:40–13:41 UTC+7 ngày 18/12, **chưa flash**. Gói: `volume 60eb104f…`, `ui 1663505e…`, `osui 88774bba…`, `shell b35edcc0…`, `volume-set 3e617eb0…`. Chi tiết: `CHANGELOG/2026-12-18.md` mục 13:47. Không commit/push.

---
## Thư viện thành phần UI `.vqe`: status bar, keyboard, clipboard, gesture, ui dùng chung (2026-12-18 11:55 UTC+7)

- **Tách thành phần:** thêm `tools/ui-kit/nova-status.h` (status bar/pin/OCV/glyph/màu
  dùng chung, tách khỏi `nova-ui.h`); mỗi component có macro version riêng.
- **Đóng gói `.vqe`:** `tools/vqe-os/vqe_os.py` sinh 5 component
  `org.novalinux.clipboard`, `.gesture`, `.ui`, `.statusbar`, `.keyboard` +
  bundle `.osui` (manifest/checksums/include/src/lib static arm64/docs) và lệnh
  `verify/list/resolve/install-rootfs`.
- **Dùng chung khi build:** `build/make_rootfs.sh` pack → resolve
  (`/root/build/vqe-osui`) → cài `/usr/share/vqe/*.vqe` + `installed.json`;
  shell + mọi app C + `qeaf-run` + Browser/Music/Video Rust link cùng bộ archive
  (`browser-ui/build.rs` gộp object package vào `libvui.a`); app `.qeapp` cài
  ngoài dùng status bar/keyboard/clipboard qua `qeaf-run` nên tự đồng bộ.
- **Đồng bộ VQEAFEngine:** mirror `libs/novalinux-osui/vqe/` (hash trùng), sửa
  `sdk/tools/vqe.py pack` chép vào `dist/vqe` (32 gói, bundle chính 30 payload),
  sync simulator Windows (`nova-ui.h`, `nova-status.h`, `nova-kb.c`,
  `nova-clipboard.h`, `nova-gesture.h`, stub pin); `test_vqe_packages.py`
  **16/16 test qua**; `qeaf-sim.exe` link lại thành công.
- **Kiểm chứng:** 6 gói verify OK (cả bằng `vqe.py` VQEAFEngine), resolve 5
  package/5 archive, `make_rootfs.sh` rc=0, 13 binary + package hot-swap lên máy
  (process người dùng giữ nguyên). Giới hạn: app hệ thống static cần
  rebuild/flash cùng rootfs; `.qeapp` cài ngoài theo runtime.
- **Build:** `out/boot-novalinux.img` (`ba40f8b3…`, 46.166.016 B) +
  `out/recovery-novalinux.img` (`54c6e79c…`, 24.584.192 B) lúc 11:51–11:52
  UTC+7 ngày 18/12, **chưa flash**. Gói: `clipboard acec1028…`,
  `gesture 84944886…`, `ui 155157f6…`, `statusbar 2df6953f…`,
  `keyboard f5d43381…`, `osui 16d5ac99…`. Chi tiết:
  `CHANGELOG/2026-12-18.md` mục 11:55; tài liệu `docs/os-libraries.md`,
  `docs/ui.md` §15.23. Không commit/push.
## Đồng bộ icon pin/status bar giữa Home và app & sửa % pin kẹt 2% (2026-12-18 10:19 UTC+7)

- **Đồng bộ visual:** gom glyph Material Icons `nv_batt_glyph_cp()`, màu
  `nv_batt_color()` (sạc accent xanh `#4C8DFF`/`#2663D6`, ≤15% đỏ
  `#FF6363`/`#C83434`, 100% xanh `#53D692`/`#168A58`) và accent Wi-Fi
  `nv_sb_accent()` vào `nova-status.c`; VQE shell (`screens_chrome.c`) và mọi
  app đều gọi chung helper; bỏ bản `battery_glyph_cp` cục bộ trong shell.
- **Sửa % pin:** `nv_batt_capacity()` giữ bù IR 150 mΩ + bảng OCV; thêm fallback
  toàn dải khi gauge kẹt thấp (`cap <= 5 && est > cap + 2` → dùng `est`), kẹt
  cao (`cap >= 98 && est < cap - 5` → `est`), vẫn override hai đầu dải và
  `Full` → 100%. Trên máy gauge kẹt `capacity=2` (`charge_counter=80160`) dù
  `voltage_now≈4.427 V`, `current_now≈-0.18 A` đang sạc taper: probe trả
  `cap=100 charging=1` thay vì 2%; kịch bản 4.064 V/−0.94 A cho ~56%.
- **Nguyên nhân lệch icon:** các binary app cũ trên máy (chưa có thể deploy)
  vẫn vẽ icon pin viền tự tạo và dùng điều kiện `|I|<150 mA` nên hiển thị 2%.
  Đã build lại rootfs và hot-swap atomic 13 binary (`nova-shell`, `nova-files`,
  `nova-browser`, `nova-browser-c`, `nova-music`, `nova-music-player`,
  `nova-gallery`, `nova-weather`, `nova-calendar`, `nova-camera`,
  `nova-wallpaper`, `nova-video-bin`, `qeaf-run`); app đang chạy giữ inode cũ
  tới khi mở lại/reboot.
- **Kiểm chứng:** probe headless `cap=100 charging=1`; ảnh shell
  `out/batt_home_new.png`/`out/batt_rot_now_small.png` và ảnh Files bản mới
  `out/batt_app_new4.png`/`batt_app_new4_bar.png` đều hiển thị 100% xanh
  `#53D692`, Wi-Fi xanh `#4C8DFF`, icon `battery_charging_full` xanh `#4C8DFF`
  cùng kích thước/vị trí pixel; giữ nguyên app DOOM/rotation của người dùng.
- **Build:** rootfs (UTC 02:45–03:01) + `out/boot-novalinux.img`
  (`3227ff59…`, 45.797.376 B) + `out/recovery-novalinux.img` (`294c11f6…`,
  24.584.192 B) lúc 03:01–03:06 UTC = 10:01–10:06 UTC+7, **chưa flash**.
  Binary rootfs: `nova-shell eabd1094…`, `nova-files b07abb04…`,
  `nova-browser e389288c…`, `nova-music 88ad1dad…`,
  `nova-video-bin e2aa41e6…`, `qeaf-run 7318f7ff…` (đầy đủ trong
  `CHANGELOG/2026-12-18.md` mục 10:19; tài liệu `docs/STATUS_BAR.md`).
  Không commit/push.
## Tối ưu phát video local: FPS 3.6 → ~30, chuyển YUV đa luồng & tích hợp vqeafengine-plyr (2026-12-18 09:07 UTC+7)

- **Convert YUV→RGB:** fixed-point LUT 256 mục cho YUV420P/YUVJ420P/NV12/NV21
  (rotation 0), bilinear luma + chroma nearest khi fit/downscale (bilinear khi
  zoom >1.25×), x-map theo view, output Vec dùng lại không zero-fill, chia hàng
  động 8 hàng cho 4 worker; fallback float cho packed/10-bit/rotation
  90/180/270. Kết quả độc lập trên máy: ~8,2–8,6 ms/frame (1080×608).
- **UI/nhịp phát:** queue FIFO 6 frame + kênh video 6 slot theo epoch (không
  xả frame tương lai), đồng hồ wallclock neo theo pts frame đầu/cuối mỗi lần
  pause/resume/seek, lead 15 ms, drop frame trễ; `video_dirty` cache RGB chỉ
  convert khi frame/zoom/pan đổi; chỉ `draw`/present khi dirty; chrome ẩn &
  rect nguyên chỉ blit đè vùng video; black fill `memset`; `vui_blit` copy
  thẳng framebuffer khi sw==w && sh==h.
- **Decoder/audio:** video decoder 3 frame thread (env `NOVA_VIDEO_THREADS`
  1..4; trước đây auto 8 tranh CPU), audio 1 thread; sửa công thức tốc độ
  audio (aplay giữ rate native, swresample `native×100/speed`); pause dừng
  decode; seek lọc preroll trước target (video+audio); hết video giữ decoder
  chờ replay/seek; seek khi pause không đẩy audio vào aplay đang dừng.
- **Thư viện mới:** vendor nguyên văn `src/plyr.rs` (sha256 `345f4cb6…`) từ
  `vqeafengine-plyr-0.1.0.vqe` (sha256 `6222f1c4…`, `org.vqeafengine.plyr`)
  vào `nova-video/src/plyr.rs`; khởi tạo/đồng bộ
  play/pause/seek/speed/controls/position/ended/fail/events. Gói là model
  điều khiển (port Plyrio), không decode/render — decode/render vẫn FFmpeg +
  nova-ui native.
- **Đo:** headless toàn bộ 1227 frame (decoder 1/2/3/4 thread): combined
  22,95/13,05/**10,84**/11,11 ms → tiềm năng 92,2 fps ở 3 thread. UI thật
  5,06 s: **fps_1s=29.99, fps_avg=29.43, presented=149, drops=0, conv_avg=8.79
  ms, draw_avg=25.53 ms**, không còn underrun aplay (baseline 3.61 fps,
  conv 233 ms, underrun ~250 ms). Pause state=2 đứng; resume fps_1s=29.99
  drops=0; seek khi pause đổi pos 20.8 s rồi resume đúng; gần cuối → state=0,
  pos=40900; replay → state=1; log aplay sau đổi tốc độ `Rate 44100 Hz`.
- **Hạn chế:** preview tức thời khi seek lúc pause chưa xác nhận; tốc độ >1×
  kèm chrome hiện có thể bỏ frame; rotation 90/270 dùng fallback float; máy chỉ
  có 6 CPU khả dụng (CPU6/7 từ chối affinity).
- **Build:** rootfs + `out/boot-novalinux.img` (`57f01b1a…`, 45.801.472 B) +
  `out/recovery-novalinux.img` (`00f441f0…`, 24.584.192 B) lúc 08:59–09:02
  UTC+7 ngày 18/12, **chưa flash**. Binary rootfs: `nova-video-bin 852c0172…`
  (đã hot-swap máy), `nova-livewall-bin 2fc9cdb8…`,
  `nova-music-player 0737ca9c…`, `nova-browser e9d7c0a9…`,
  `nova-shell 268ff66d…`. Chi tiết/hạn chế/bằng chứng:
  `CHANGELOG/2026-12-18.md` mục 09:07; tài liệu `docs/media-libraries.md`,
  `docs/ui.md` §15.22. Không commit/push.
## Sửa trạng thái/dung lượng pin & icon pin Material Icons theo % + sạc (2026-12-18 01:55 UTC+7)

- **Logic pin:** `nv_batt_capacity()` kẹp 0..100, `Full`→100, bù IR (~150 mΩ)
  trước khi tra OCV và bỏ điều kiện phụ thuộc dòng tức thời để phần trăm không
  nhảy giữa gauge thô 2% và OCV 100% khi dòng sạc đổi; `charging` chỉ đúng khi
  `status == "Charging"` (sửa lỗi `Not charging` khớp `"Charg"`, `Unknown`/`Full`
  bị coi là sạc), `batt_charging()`/`batt_text()` đồng bộ.
- **Icon pin:** thay hình vẽ tay (có 2 khối đen lỗi) bằng glyph Material Icons
  trong `MaterialIcons-Regular.ttf`: `battery_0_bar..6_bar` theo %,
  `battery_full` 100%, `battery_charging_full` khi sạc, `battery_unknown`;
  áp dụng ở `nova-status.c` (mọi app/Browser/QEAF) và `screens_chrome.c` (VQE
  shell); Wi-Fi/cột sóng canh theo bề rộng chuỗi %. Sửa `browser-ui/build.rs`
  thêm `rerun-if-changed` cho `nova-status.c`/`nova-ui.h` để Browser/video
  rebuild đúng.
- **Kiểm chứng:** render PIL codepoint font; biên dịch static shell + toàn bộ
  rootfs; chụp máy thật `batt_home_crop.png`/`batt_app_crop.png` xác nhận icon
  sạc Material + 100% (điện áp 4.43 V, dòng -0.61 mA), không còn lỗi icon.
- **Build:** rootfs + `out/boot-novalinux.img` (`79f0bfc0…`) +
  `out/recovery-novalinux.img` (`1563635c…`) lúc 01:52–01:53 UTC+7 ngày
  18/12, **chưa flash**. Hash binary: `nova-shell 268ff66d…`,
  `nova-wallpaper e7319400…`, `nova-files cb4bf953…`,
  `nova-browser 5d2faf5b…`, `nova-video-bin e803c730…`,
  `qeaf-run 71636a82…`.
- Chi tiết + hạn chế: `CHANGELOG/2026-12-18.md` mục 01:55; tài liệu
  `docs/STATUS_BAR.md`.
## Kéo thả biểu tượng Home Screen, Jiggle Mode, edge scroll & lưu layout (2026-12-18 00:43 UTC+7)

- **Tính năng:** nhấn giữ kéo icon trên Home Screen vào chế độ sửa (jiggle +
  nút Xong), icon nổi phóng to 118% + đổ bóng, khung slot preview accent; vùng
  biên 28 dp giữ 450 ms tự chuyển trang (mép phải trang cuối tạo trang mới);
  cùng trang dồn chuỗi icon kiểu shift, khác trang đẩy icon ô đích về ô nguồn;
  thả lưu chính xác `(page,row,col)` vào `/opt/state/home_layout` (fallback và
  vẫn ghi `home_order`); giữ 1 s trên icon khác để tạo thư mục, thả lên tile
  thư mục để gộp; sửa lỗi `vq_folder_create` ghi đè tên thư mục cũ.
- **Debug/test:** shell debug thêm `drag x y`/`drop x y`; đã test thật reorder
  cùng trang, preview, jiggle frames, edge scroll phải + tạo trang mới, edge
  scroll trái + cross-page occupied, gộp thư mục (`Thùng chứa 2` tạo mới,
  `Thùng chứa 1` giữ nguyên), lưu qua restart shell, vtouch chạm thật + nút
  Xong; khôi phục layout/home_order/folders gốc sau test.
- **Build:** rootfs + `out/boot-novalinux.img` (`229d3e1c…`) +
  `out/recovery-novalinux.img` (`9b2fce63…`) đã build lúc 00:34–00:35 UTC+7
  ngày 18/12, **chưa flash** (chờ xác nhận). `nova-shell` rootfs/hot-swap:
  `28dd83c5…`; `nova-wallpaper` `da3fa323…`; `nova-livewall` `90dc685d…`;
  `nova-livewall-bin` `b826fda9…`.
- Chi tiết đầy đủ + bằng chứng + hạn chế: `CHANGELOG/2026-12-18.md` mục 00:43;
  tài liệu `docs/ui.md` §15.21, `docs/gesture.md`.
## Ứng dụng Hình nền: ảnh/video → hình nền & hình nền động (2026-12-17 22:45 UTC+7)

- **Tính năng:** App hệ thống `nova-wallpaper` (builtin `wallpaper`) quét ảnh/video
  trong `/opt/storage` (≤3 cấp) và các thư mục ảnh/video chuẩn; hiển thị
  thumbnail/preview và cho đặt làm Hình nền, Hình nền động, Hình nền màn hình
  chờ, Hình nền động màn hình chờ. Ảnh động dùng Ken Burns 540×1170/8 fps/48
  khung; video chuyển bằng `/usr/bin/nova-livewall` (Rust musl-dynamic qua
  FFmpeg chroot: `pack` NVLP hoặc `still` BMP 1080×2340).
- **Shell:** `shell_wallpaper()` có slot Home/Lock riêng, ưu tiên gói NVLP
  `/opt/state/[lock_]wallpaper_live.pack` (mmap RGB565 → ARGB double buffer)
  rồi ảnh tĩnh `/opt/state/[lock_]wallpaper.jpg` (JPEG/PNG/BMP/GIF), Lock
  fallback về Home; `shell_livewall_tick()` + `nv_wait(40 ms)` khi Home/Lock
  đang động; cache theo `shell_wallpaper_generation()`; `shell_launch()` reload
  sau app. Định dạng NVLP và kiến trúc: `docs/wallpaper.md`, `docs/ui.md` §15.20.
- **Kiểm thử thật:** UI list/detail/busy/done với ảnh + video; cả 4 chế độ cài;
  frame Home/Lock động khác MD5 qua 1 s, frame tĩnh giống hệt; PNG/BMP tĩnh
  decode được; Back gesture + Home suspend/resume giữ nguyên state/PID; CPU
  shell khi Home động 8 fps đo 571 tick/10 s (~57% một nhân) sau tối ưu.
- **Build:** rootfs + `out/boot-novalinux.img` (`c6a348c3…`) +
  `out/recovery-novalinux.img` (`6bb6c3a9…`) đã build lúc 22:16–22:40 UTC+7,
  **chưa flash** (chờ xác nhận). Binary rootfs đã hot-swap khớp hash:
  `nova-shell 924200d3…`, `nova-wallpaper da3fa323…`,
  `nova-livewall 90dc685d…`, `nova-livewall-bin b826fda9…`.
- Chi tiết đầy đủ + bằng chứng + giới hạn: `CHANGELOG/2026-12-17.md` mục 22:45.

## VQEAF Store thành ứng dụng mặc định của ảnh (2026-12-17 22:26 UTC+7)

- **Preload app hệ thống:** ảnh rootfs mang sẵn
  `usr/share/qeaf/preload/vqeaf-store.qeapp` (`org.vqeaf.store` 1.0.0, arm64,
  ABI v9, HMAC khớp khoá dev). `init` chạy `/usr/bin/qeaf-preload` sau khi
  mount `/opt`, **trước** khi `nova-shell` khởi động: gói chưa cài hoặc ảnh
  mới hơn → `QEAF_INSTALLER=preload /usr/bin/qeaf-install`; bản đã cài mới
  hơn → giữ; marker `/opt/state/preload/<id>` + `system=1` trong
  `.qeaf-install`; log `/opt/state/preload.log`; lỗi không chặn boot.
- **Nova shell coi app preload là app hệ thống:** `shell_app_is_system()`
  (`tools/shell/shell_core.c`) đọc marker; long-press không có "Gỡ cài đặt";
  trang Thông tin ứng dụng ghi nguồn "Hệ thống" và chỉ có "Đóng" (ẩn "Gỡ
  cài đặt"). App bị xoá khỏi `/opt/apps` được cài lại ở lần boot sau.
- **Build/docs:** `build/make_rootfs.sh` kiểm `usr/bin/qeaf-preload` +
  `usr/share/qeaf/preload/vqeaf-store.qeapp`; cập nhật `docs/novalinux.md`
  (§4.1), `docs/qeaf.md`, `docs/ui.md`, `tools/qeaf/README.md`,
  `CHANGELOG/2026-12-17.md` entry 22:26.
- **Kiểm chứng:** HMAC gói khớp verifier; host test `qeaf-preload` 8/8;
  `bash -n` các script. Chưa build/flash ảnh (WSL bị chặn), C shell chưa
  compile trong phiên; dịch vụ `catalog_server.py` (Python) chưa có trên
  thiết bị nên app chạy offline với danh mục nhúng.

## Bảo mật cài đặt kiểu Android, xác thực chữ ký số & màn hình lỗi (2026-12-17 20:29 UTC+7)

- **Nguyên nhân lỗi trên máy:** `qeaf-install` cũ không kiểm kiến trúc/chữ ký;
  gói Store `vqeaf-store-x86_64.qeapp` cài thành công rồi `qeaf-run` mới chết
  `module architecture mismatch`. Từ nay gói x86_64 bị từ chối trước khi giải
  nén: `ERROR ARCH_UNSUPPORTED Ứng dụng chỉ hỗ trợ kiến trúc x86_64; thiết bị này
  cần arm64`.
- **Verifier C mới:** `tools/qeaf/src/qeaf-verify.c` + `qeaf_crypto.c`
  (`build-verify.sh` → `/usr/bin/qeaf-verify` static arm64, thêm vào rootfs):
  - ZIP an toàn: từ chối traversal/`..`/`\`/ký tự điều khiển/thư mục thô/
    symlink/entry trùng/entry mã hóa/ZIP64.
  - `SIGNATURE` HMAC-SHA256 bắt buộc (header `VQEAF-QEAPP-V1`, khoá dev trong
    SDK) → `SIGNATURE_MISSING`/`SIGNATURE_INVALID`.
  - `PUBLISHER.SIG` Ed25519 (nếu có) xác thực bằng crypto thuần C (SHA-512 +
    Ed25519 RFC 8032), kiểm fingerprint/key_id → `PUBLISHER_SIGNATURE_INVALID`.
  - `manifest.json`: format/form_version/id/name/version/entry/icon/ABI 2–9/
    permissions/architecture (chỉ arm64/aarch64); icon đúng 16384 B; module
    `.qen`: magic/header/ABI/arch/hash FNV/import/export lifecycle; không trần
    8 MiB.
  - `.vqea`: HMAC outer (`VQEAF-VQEA-V1`) + `manifest.vqea.json`
    (`package.size`/`sha256`, `entry` khớp payload), rồi verify inner `.qeapp`.
- **`qeaf-install` (Android-style):** verify trước, giải nén sau; staging ext4
  `/opt/state`; metadata ẩn `/opt/apps/<id>/.qeaf-install`; cập nhật phải cùng
  publisher fingerprint (`SIGNATURE_MISMATCH`) và không hạ version
  (`VERSION_DOWNGRADE`, trừ `--allow-downgrade`); `--verify-only`; mọi lỗi in
  `ERROR <CODE> <message>`; vẫn không giới hạn kích thước/số entry.
- **UI lỗi trên thiết bị:** Files M_INSTALL thêm trạng thái lỗi/thành công,
  hiển thị chữ ký/nhà phát triển/quyền, màn hình "Không thể cài đặt" (mã lỗi,
  thông báo, Đóng/Thử lại) và "Đã cài đặt" (Xong); Browser chạy cài đặt nền
  (`EngEvent::InstallResult`) với màn hình tiến trình/lỗi/thành công riêng.
  Sửa snapshot debug của Files dùng `fb.mem2`.
- **VQEAFEngine đồng bộ:** `sdk/compiler/qen.py` bỏ trần 8 MiB
  (`0xFFFFFFFF`); `sdk/qeapp/device.py` mirror kiểm tra HMAC/Ed25519, ZIP,
  manifest, arch, module/ABI; cập nhật `docs/SIGNING.md`,
  `docs/OS_ALIGNMENT.md`, `docs/VQEA_FORMAT.md`, `docs/ARM64.md`,
  `docs/README.md`, `sdk/cli/README.md`, docstring `package.py`/`publisher.py`,
  prompt/skill `qeafengine-agent`, `CHANGELOG.md`.
- **Kiểm thử:** verifier host khớp RFC 8032 vector 1; gói ký HMAC+Ed25519
  verify OK, thiếu chữ ký `SIGNATURE_MISSING`, sửa manifest
  `SIGNATURE_INVALID`, `.vqea` outer OK; host installer nâng version OK, hạ
  version `VERSION_DOWNGRADE`, đổi publisher `SIGNATURE_MISMATCH`; thiết bị
  CLI Store x86 `ARCH_UNSUPPORTED`, gói arm64 verify/install/run `start()=0`;
  Files UI (appcmd) chạy lỗi → Thử lại → Đóng → cài gói arm64 → Xong thành
  công; Browser UI chụp ảnh màn hình lỗi `ARCH_UNSUPPORTED`; VQEAFEngine
  DeviceCompatibilityTests + PublisherSigningTests 19/20 pass (1 lỗi môi
  trường `qeaf-sim.exe` không đọc file tạm WSL).
- **Build/flash:** đã flash bản giữa `f71083a6…`/`411ede16…` (`VERIFIED`,
  `out/boot-novalinux.img` hiện là bản cuối `69ae5e72…`/`e9d71319…` chưa flash
  thêm do chưa có xác nhận mới; binary cuối đã hot-swap trên máy). Chi tiết,
  hash từng binary và cleanup ở [`CHANGELOG/2026-12-17.md`](CHANGELOG/2026-12-17.md)
  mục 20:29.

## ABI v9, bỏ giới hạn kích thước `.qeapp` & tối ưu download trình duyệt (2026-12-17)

- **ABI v9 (đồng bộ VQEAFEngine):** xác nhận toàn bộ header
  `tools/qeaf/include/*.h` (`qeaf_api.h`, `qeaf_native_abi.h`, `qeaf_net.h`,
  `qeaf_os_services.h`, `qeaf_time.h`, `qeaf_storage.h`, `qeaf_material.h`)
  byte-identical với `D:\desktop-webapps\VQEAFEngine\framework\application_api`;
  runtime `qeaf-run`/`qeaf_host`/`qen_loader` chọn bảng v6/v7/v8/v9 theo
  `abi_version`, quyền `net.internet` (`1<<5`), tối đa 8 socket IPv4 TCP/UDP
  không chặn, connect timeout 10 s, IO tối đa 1 MiB/lần. `qen_loader.c` kiểm
  import khác ABI cho cả v8/v9 (trước chỉ tới v7) và kiểm overflow section
  64-bit. Sửa `tools/qeaf/test-host.sh` copy manifest ABI9 sang entry/arch
  `x86_64` để probe chạy trên host (`ABI9_OK`, `ABI9_PERMISSION_OK`).
- **Bỏ giới hạn cài `.qeapp`:**
  - `tools/qeaf/src/qen_loader.c`: bỏ `QEN_MAX_MODULE = 8 MiB` và kiểm tra
    "loadable sections exceed module budget"; vẫn kiểm `module_size` khớp file
    và giới hạn field `uint32` (≈4 GiB), overflow/mmap an toàn.
  - `tools/qeaf/src/qeaf_host.c`: bỏ trần `read_file` 32 MiB (đọc theo
    malloc; lỗi sạch nếu thiếu RAM); `qeaf-run.c`: manifest cap nâng lên
    16 MiB (chỉ bảo vệ JSON, không phải giới hạn gói).
  - `rootfs-overlay/usr/bin/qeaf-install`: giải nén/stage trên
    `/opt/state/.qeaf-inst.<pid>` (ext4 userdata, tránh tmpfs `/tmp` 2.7 GiB),
    trap dọn staging, chuẩn bị đủ `fonts/`/`advanced/`/`run.sh`/`app.conf`,
    swap vào `/opt/apps/<id>` bằng rename/move cùng filesystem, giữ `data/`
    cũ và rollback nếu lỗi; kiểm `entry` không thoát khỏi package (`..`/
    absolute). Không giới hạn size/entry.
  - `tools/files/main.c`: `.qeapp`/`.vqea` >32 MiB vẫn có thumbnail icon
    (stream `unzip -p`; chỉ ảnh trực tiếp giữ guard 32 MiB); thông tin
    NovaFiles cập nhật "QEAF ABI v9".
  - Tài liệu `docs/qeaf.md`, `docs/downloads.md`, `docs/rust-qeapp-prompt.md`,
    `docs/browser.md`, `docs/ARCHITECTURE.md`, `docs/DEVELOPMENT_ROADMAP.md`,
    `docs/ui.md`, `README.md`, `docs/README.md`, `tools/qeaf/README.md` bỏ
    trần 512 KiB/32 entry/8 MiB/32 MiB cũ và bổ sung ABI v9 (lưu ý compiler
    SDK `qen.py` vẫn có `MAX_MODULE_SIZE = 8 MiB` riêng).
- **Tốc độ download trình duyệt:** `nova-browser` không còn ép render/present
  toàn màn hình 1080×2340 liên tục khi có download (nguyên nhân chính làm
  CPU/DRM bị chiếm, Chromium tải chậm): bỏ `has_active() -> dirty` mỗi vòng,
  spinner/tiến trình vẽ lại ~10 fps (100 ms), `DownloadProgress` không bật
  `dirty` cho từng byte trong khi trạng thái không đổi, `wait` 80 ms khi bận
  (thay 120/250 ms).
- **Kiểm thử / bằng chứng (18:32 UTC+7):**
  - Host: `bash tools/qeaf/test-host.sh` → `ABI7_OK`, `ABI7_PERMISSION_OK`,
    `ABI8_OK`, `ABI9_OK`, `ABI9_PERMISSION_OK`; 7 header `tools/qeaf/include/*.h`
    byte-identical với VQEAFEngine; module x86_64 9,439,580 byte (vượt trần cũ
    8 MiB) nạp/chạy `start() = 0` bằng `qeaf-run-host`.
  - Thiết bị: gói `.qeapp` arm64 có `app.qen` 9,439,516 B nén còn 18,123 B →
    `qeaf-install` `INSTALL-OK` + `qeaf-run: abi=6 ... start() = 0`; gói có asset
    40 MiB → đọc `read_file` báo `[app] BIGREAD-OK`, cài lại giữ `data/keep.txt`;
    probe ABI9 chạy trên máy: `V9-CREATE abi=9`, `V9-ECHO 9 pong:ping`,
    `V9-LIMIT -4`, `V9-STOP 1`. Download 100 MiB loopback trong nova-browser UI:
    2.07 s (48.3 MB/s), file đủ 104,857,600 B; headless Chromium sync-XHR
    64 MiB 2,233 ms (~28.7 MB/s) làm mốc so sánh.
- **Build / flash (đã xác nhận người dùng và `VERIFIED`):**
  - `out/boot-novalinux.img` — sha256 `4da6917862a71145290bafd18950c4dba150ec4af83cbd987aa656780b59ccec` — flash `VERIFIED`
  - `out/recovery-novalinux.img` — sha256 `b24cc6b5683c52508ad7d66b7403e71b85b17e55d108a480607de6172ad3faad` — flash `VERIFIED`
  - `/usr/bin/qeaf-run` — sha256 `217f72786459afa7fd4db11874670f213fafaec18660ce0d869a6bfd15d37dee`
  - `/usr/bin/qeaf-install` — sha256 `6ca496f2863f766b3266ad7e2a29fe21284c573487c4e8e52b8758133739eec1`
  - `/usr/bin/nova-browser` — sha256 `f162d21e6e8208c135e3eaa56805ad0ec91b3d67e9cba6450ac54b1a7823b4b5`
  - `/usr/bin/nova-files` — sha256 `5ff714772684d06679db21a135c12fc854133bed28998059c9f2627371bcac53`
  - `/usr/bin/nova-shell` — sha256 `9d9d433488d786c223ff99ee738da2bf94878b33a6370ebbc3bbea59a32fd206`
  - Sau reboot: hash trên máy khớp ảnh; đã dọn app/file test, session browser
    `127.0.0.1`, kill Chromium test và khôi phục `screentimeout=60`,
    `deepsleep=0`, `font_scale=100`, `brightness=3679`, `theme=dark`,
    `rotation=0`. Lưu ý: compiler SDK `qen.py` vẫn có `MAX_MODULE_SIZE = 8 MiB`
    khi build `.qen`; OS đã bỏ giới hạn này.

## Hoạt ảnh mở app/game tham khảo Homo-OS (2026-12-17)

- **Nguồn tham khảo:** `Homo-OS/homo/framework/desktop.c`
  (`app_transition_path`, `app_transition_step`, `APP_OPEN_DURATION = 320`,
  `APP_CLOSE_DURATION = 250`, `APP_CORNER_RADIUS = 20`) và
  `Homo-OS/homo/platform/linux/fb_transition.c` (thẻ trắng bo góc, coverage
  ngang chống răng cưa, ảnh nền giữ nguyên sau thẻ).
- **Shell VQE (`nova-shell-vq.c`)**
  - `shell_anim_open()`: thẻ trắng mọc từ **đúng hình chữ nhật icon** của
    app/game được chạm lên toàn màn hình, **320 ms**, ease-out cubic
    (`1024 - (1024-t)^3 / 1024^2`), bán kính góc giữ bằng bán kính icon
    (`icon * 22%`) gần hết hành trình rồi vuông dần trong ~15% cuối để khớp
    mép màn hình — theo đúng `app_transition_step()` của Homo-OS.
  - `shell_anim_close()`: thẻ thu ngược về đúng icon trong **250 ms**, bo
    góc sớm khi bắt đầu thu, frame cuối trả thẳng ảnh nền Home (không nháy
    thêm icon trắng), giống nhánh `reveal_target` của Homo-OS.
  - `fill_card()` vẽ góc bo có anti-alias bằng coverage ngang và blend với
    ảnh nền XRGB thay vì cắt bậc thang; nền Home chụp một lần lúc mở
    (`tsnap`) và được giữ nguyên sau thẻ.
- **Lấy đúng rect icon:** `vq_app_tap()` trong `screens_chrome.c` đọc
  `x/y/w/h` của node VQE được chạm (ô Home/Apps có padding 8dp + hàng
  nhãn, ô thư mục 56dp pad 4dp/side, dock đúng 60dp) và gọi
  `shell_anim_origin()`; điểm rơi về dùng icon 60dp quanh điểm chạm cho
  thẻ Recents/widget. `shell_tap_x/y` cũng chuyển sang tâm icon thật.
- Đã build và kiểm tra trên máy thật: mở Files từ icon chạy animation
  không crash, đóng app chạy animation thu về Home; các luồng overlay
  Control Center / Home / Recents không đổi.

---

## Chuẩn hóa cử chỉ đa hướng & xoay màn hình (2026-12-17)

- **NovaGesture Core (`tools/ui-kit/nova-gesture.c/.h`)**
  - Xuất ngưỡng động theo màn hình logic hiện tại (`ng_edge_width`,
    `ng_top_height`, `ng_bottom_height`, `ng_commit_distance(zone)`,
    `ng_hold_ms`), clamp theo SW/SH. `ng_set_screen()` reset state khi kích
    thước/xoay đổi để cử chỉ cũ không commit nhầm trục.
  - Ngưỡng: `edge_width = 30dp` (≈90 px), `top_height = 50dp` (≈150 px),
    `bottom_height = 57dp` (≈171 px); `swipe_threshold`: cạnh 73dp
    (≈219 px), trên 80dp (≈240 px), dưới 87dp (≈261 px);
    `recent_hold_ms = 350`; slop giữ yên 3dp (di chuyển vượt slop reset
    đồng hồ giữ).
  - Vuốt cạnh trái/phải **luôn Back** (giữ lâu không còn đổi thành App
    Switch). Vuốt dưới lên nhanh → Home; vượt ngưỡng rồi **giữ yên
    ≥350 ms** → Recent Apps (kể cả `ng_peek()` báo trước khi nhấc tay; vuốt
    chậm liên tục vẫn là Home). Cạnh trên → Control Center. Vuốt giữa màn
    hình theo dọc/ngang không bị NovaGesture chiếm.
- **Lớp input (`nova-ui.c`)** dùng chung ngưỡng NovaGesture (fallback nội
  bộ cũng theo ngưỡng động), live Recent Apps 350 ms, reset `g_nav_fired`
  mỗi touch; `nv_ui_init()`/`nv_set_rotation()` gọi `ng_set_screen(fb.w,
  fb.h)` sau khi DRM đổi rotation, `nv_touch_map()` đổi raw panel → logical
  display (0/90/180/270). Vùng capture top/back/bottom của shell, Browser
  Rust, Files... lấy từ cùng ngưỡng nên tự cập nhật khi xoay.
- **Shell VQE (`nova-shell-vq.c`, `screens_system.c`)**
  - Edge Back trong Control Center ưu tiên trước slider và được nhận diện
    cả ở `NV_EV_DRAG` lẫn `NV_EV_DROP` (origin → release), nên vẫn đóng
    sheet khi shell gộp mất mẫu DRAG ở landscape hoặc khi slider trùng vùng
    cạnh. Kéo mở Control Center từ top strip Home dùng vị trí nhấc tay thực
    tế để quyết định mở/đóng; top-swipe từ Recents/app dùng NovaGesture.
  - Overlay backdrop `vq_build_control()` reload/clear khi kích thước xoay
    khác kích thước ảnh chụp app (không blit ảnh portrait lên sheet
    landscape).
  - Vuốt dọc giữa trong danh sách Apps/Settings vẫn cuộn nội dung; fallback
    DROP nếu không có mẫu DRAG.
- **App giữ trạng thái khi Home/Recents:** Files, Gallery, Camera,
  Calendar, Weather, Music C và Rust `nova-music-player`/`nova-video` đều
  ghi đích `home`/`recents`/`control` rồi `nv_save_backdrop()` (chỉ CC),
  nhả DRM, `SIGSTOP`; resume trong `suspend_app()`/`shell_suspend_*` khôi
  phục UI và tính lại kích thước cho rotation mới. Files khi trình phát con
  SIGSTOP đọc đúng `after_app` (`home`/`recents`/`control`) để mirror handoff
  và gửi lại `SIGCONT` cho cùng tiến trình con khi resume.
- **QEAF runtime (`tools/qeaf`)** link `nova-gesture.c`; input evdev scale
  trục theo `EVIOCGABS`, map qua `nv_touch_map`, đưa toàn bộ vùng biên cho
  NovaGesture: cạnh trái/phải → `KEY_BACK` trong app; trên → handoff
  `control` + backdrop; dưới nhanh → `home`, giữ yên 350 ms → `recents`
  (live peek, suspend giữ nguyên handle/game state, không exit); chạm/ngắn
  trong vùng biên mà không thành cử chỉ được replay cho app/game, còn dải
  status/top thì không replay. Middle touches (joystick/scroll/page) luôn
  chuyển cho app/game.
- **Kiểm thử:** `tools/ui-kit/test_gesture.c` mở rộng 35 check (ngưỡng,
  Home/Recents hold 350 ms, vuốt chậm liên tục, cạnh giữ lâu vẫn Back, live
  peek, hủy khi xoay, toàn bộ luật ở 2340x1080). Trên máy thật đã kiểm
  chứng: Files ở portrait + landscape (Back 2 cạnh, Home, Recent Apps giữ
  350 ms và resume đúng PID, Control Center từ cạnh trên không đóng app,
  đóng CC bằng Back trái/phải trả lại Files cùng PID ở landscape); QEAF
  CodeEditor ở portrait (top-swipe CC, Home, Recents resume đúng PID, Back
  key trong app); Home top-swipe mở CC ở landscape; vuốt ngang đổi trang
  Recents (portrait); cuộn dọc giữa màn hình trong Files (portrait). Hình
  học xoay/landscape cho mọi luật được kiểm bằng 35 check host và test
  cảm ứng thật trên shell/Files. Thiết bị đã khôi phục cấu hình sạch
  (`screentimeout=60`, `brightness=3679`, `font_scale=100`, `theme=dark`,
  `rotation=0`, `deepsleep=0`).

---

## Control Center overlay & thẻ media động (2026-12-17)

### Control Center là overlay thật, không đóng ứng dụng

- Trước đây vuốt xuống từ app làm app nhả DRM/kết thúc rồi shell mới dựng
  Control Center (kèm hiệu ứng đóng app). Nay mọi app (Files, Music,
  Gallery, Camera, Calendar, Weather, Browser C/Rust, trình phát Rust,
  QEAF runtime) đều chụp khung hình hiện tại vào `/run/nova_cc_backdrop`
  (`nv_save_backdrop()` trong `nova-ui.c`, FFI `browser_ui::save_backdrop`),
  ghi `/opt/state/after_app` = `control`, nhả DRM rồi **SIGSTOP** giữ
  nguyên tiến trình/trạng thái (không exit).
- `shell_launch()` nhận handoff `control`: bỏ qua `shell_anim_close()`,
  lưu app index vào `shell_cc_handoff_app`. Main loop VQE nạp backdrop
  (`vq_cc_backdrop_load()`), dựng sheet ở reveal 0 rồi `cc_settle(height)`
  để sheet trượt xuống trên nền khung hình app (làm tối + panel đục hơn
  khi có backdrop app để chữ không bị lem).
- Đóng Control Center bằng kéo lên/back: `cc_anim_step()` thay vì về Home
  sẽ `shell_launch_no_anim = 1; pending_launch = app` để đánh thức đúng
  app cũ (cùng PID, nguyên state). Files mở trình phát media: khi player
  SIGSTOP, Files cũng SIGSTOP; lúc đóng Control Center Files gửi lại
  `SIGCONT` cho chính player đó thay vì giết player. QEAF suspend thì
  đóng/mở lại evdev và khôi phục rotation.
- Mọi app xử lý `NV_GESTURE_NOTIF` (kể cả QEAF runtime đọc evdev trực tiếp)
  và tự suspend khi vuốt xuống; app không còn bị đóng trước khi Control
  Center hiện.
- **Nền overlay đục theo môi trường + tối ưu vuốt (2026-12-17):**
  - Ảnh chụp app không còn đặt trong suốt trực tiếp. `vq_cc_backdrop_load()`
    thu nhỏ/làm mờ mạnh (ô 24 px), pha với dải màu theo theme (tím than
    cho theme Tối, lavender sáng cho theme Sáng) và phóng to bilinear
    thành một lớp nền **opaque 100%**; thanh status dùng ink tối ở theme
    Sáng. Không còn chữ app lem qua Control Center; đổi theme khi đang
    mở sẽ dựng lại lớp nền ngay.
  - Thêm cache `cc_frame` + `shadow` ghép theo phần chênh (delta rows)
    cho thao tác kéo/animation: thay vì VQE dựng lại toàn bộ Control
    Center (~66 ms/frame đo bằng `perf`), mỗi khung hình chỉ copy các
    hàng thay đổi + `present` (bị giới hạn bởi vblank, mục tiêu 60 fps).
    Slider kéo nhanh được vẽ lại trực tiếp vào cache
    (`vq_cc_slider_fast_update`: khôi phục dải card sạch + vẽ
    pill/knob có anti-alias) thay vì redraw toàn màn.

### Thẻ media chỉ hiện khi đang phát, theo metadata tệp

- `screens_system.c`: bỏ card tĩnh "Không có nội dung đang phát". Thẻ chỉ
  được dựng khi `/opt/state/media` có phiên media thật (có `APP`, `ID`,
  `TITLE` và `STATE` là `play`/`pause`); hiện tiêu đề, nghệ sĩ, album,
  trạng thái Đang phát/Tạm dừng, icon nhạc/video và icon trạng thái. Khi
  không có phiên/none/stop thì thẻ biến mất và bố cục dồn lên; khi mở
  Control Center, `vq_cc_media_poll()` tự rebuild nếu metadata/trạng thái
  đổi.
- Producer metadata: `tools/music/main.c` đọc ID3v2 (TIT2/TPE1/TALB, có
  fallback tên tệp) và công bố phiên `nova-music` lên daemon
  `nova-media` (fallback `/opt/state/media` khi không có daemon); Rust
  `nova-music-player`/`nova-video` thêm module `nova_media::session` để
  công bố metadata/trạng thái; Browser Rust poll HTML5 audio/video bằng
  `Runtime.evaluate` (mediaSession metadata/og:title/trang) và công bố
  phiên `nova-browser`. Session tự đóng khi dừng/thoát nên thẻ tự ẩn.

### Đã kiểm chứng trên máy thật (2026-12-17)

- Flash recovery (`VERIFIED` boot + recovery), hash binary khớp rootfs.
- Control Center từ Home không còn thẻ media khi `/opt/state/media` rỗng/
  cũ; phát nhạc trong Music → vuốt xuống: sheet trượt trên khung hình
  Music (app PID giữ nguyên, process T), thẻ hiện "Frosted Pride / Chưa
  rõ nghệ sĩ / Đang phát"; đóng sheet bằng vuốt lên: Music tiếp tục
  phát, cùng PID, `STATE=play`; dừng phiên/kill app: thẻ tự ẩn ngay khi
  Control Center đang mở.
- Vuốt xuống + mở Control Center + đóng trả lại app đã test với Files,
  Gallery, CodeEditor (QEAF), Browser Rust và video mở từ Files (trả lại
  đúng player đang phát). Thao tác tile/slider trong Control Center
  (đổi theme, kéo sáng) hoạt động sau khi mở từ app.
- Kiểm chứng thêm bản 02:xx 2026-12-17: nền overlay đục theo theme Tối/
  Sáng không lem chữ app (kể cả khi kéo dở sheet thấy nền mờ màu),
  slider kéo cập nhật mượt không lệch màu, đóng sheet trả lại Files cùng
  PID, theme Tối khôi phục đúng.

---

## ABI v8 — Dịch vụ hệ thống dùng chung (2026-12-16, SDK 0.1.0)

### Runtime QEAF (`tools/qeaf`)

- `qeaf_app_api_v8` là **superset tương thích ngược** của v7 (bảng v6/v7 giữ
  nguyên byte-for-byte). Kích thước bảng trên arm64: **224 byte** (2×u32
  header + 27 con trỏ).
- 10 callback mới:
  - Clipboard dùng chung: `clip_set_text`, `clip_set_uri`, `clip_set_file`,
    `clip_peek`, `clip_count`, `clip_clear`.
  - Bàn phím hệ thống (IME): `ime_request`, `ime_poll`, `ime_cancel`.
  - Cỡ chữ hệ thống: `font_scale_percent`.
- `qeaf-run` chọn bảng theo `abi_version`: **v8** cho module ABI 8, **v7** cho
  module ABI 7, **v6** cho module ABI 2–6.
- Clipboard dùng `nova-clipboard` (lưu tại `/opt/state/clipboard.d`, tối đa 24
  mục, 4 loại TEXT/FILE/IMAGE/URI). `clip_set_file` cần quyền `storage.read`.
- IME là **overlay cục bộ trong `qeaf-run`** (`qeaf_host.c` + `qeaf-run.c`),
  dùng đúng `nova-kb` (`kb_rows`/`kb_layout`/`kb_hit`/`kb_telex_*`) — không
  dùng Unix socket `/run/nova-ime.sock` cho app QEAF. `qeaf_host_present()`
  vẽ toolbar + phím (hoặc panel clipboard) sau khung hình app; chạm trong vùng
  bàn phím do overlay xử lý, chạm phía trên vẫn trả cho app. TEXT bật Telex VI
  theo `/opt/state/kb_vi`; NUMERIC dùng trang số; PASSWORD không Telex, không
  clipboard, không ghi log. Cần quyền `input.receive`; host headless trả `-1`.
- Toolbar bàn phím hệ thống có nút **Clipboard** mở lịch sử 24 mục
  (`kb_clip_draw/tap/payload` trong `nova-kb.c`); phân trang theo số hàng thật
  và nút `x` đóng. Chỉ TEXT được dán vào bộ đệm IME; PASSWORD/NUMERIC bị chặn.
- `font_scale_percent` đọc `/opt/state/font_scale` và kẹp trong **85–150%**.
- Header C `framework/application_api/qeaf_api.h` / `qeaf_native_abi.h`, wrapper
  `qeaf_os_services.h`, và API Rust `ApiV8` trong `sdk/rust/src/api.rs` đã có
  đủ kiểu dữ liệu và kiểm tra runtime.
- `qen_loader.c`: module được map cố định tại **`0x40000000`**; hỗ trợ
  relocation `ABS64`/`R_X86_64_64` **chỉ trong vùng data** (bảng con trỏ dữ
  liệu), từ chối ABS64 trong code. `read_file` mở rộng trần lên **32 MiB** cho
  WAD/media lớn.

### Ứng dụng hệ thống

- **Music** (`nova-music`, `tools/music/main.c`): giao diện thư viện kiểu
  YouTube Music + màn hình phát full-bleed, Material Icons, mini player, màu
  theo hash bài hát, shuffle/repeat (repeat-one), elapsed time. `nova-music-player`
  (Rust) giữ giao diện player và dùng cover/fallback màu.
- **Gallery** (`nova-gallery`, `tools/gallery/main.c`): giao diện Google
  Photos — lưới 4 cột bo góc, nhóm theo ngày, tab Ảnh/Tìm kiếm/Thư viện,
  viewer tối với yêu thích và thông tin ảnh, Material Icons.
- **Browser** (`nova-browser`, Rust): thanh điều hướng chuyển xuống **đáy**
  (Back/Forward/Search/Tabs/Menu), trang mới nền cam kiểu Vivaldi, tab switcher
  6 thẻ, menu bottom-sheet, sheet Dấu trang/Lịch sử, Material Icons.
- **Download manager**: thêm crate `browser-download` và tích hợp đầy đủ vào
  trình duyệt: `Page/Browser.downloadWillBegin/Progress`, CDP browser-level,
  tiến trình, huỷ (`Browser.cancelDownload`), đồng bộ thư mục, giao diện Tải
  xuống mới (đang tải % + thanh tiến trình + huỷ; hoàn tất mở/xoá; xoá danh
  sách đã xong). Xem [docs/downloads.md](docs/downloads.md).
- **UI kit dùng chung**: `nv_icon(cx, cy, size, rgb, cp)` trong
  `tools/ui-kit/nova-ui.{c,h}` nạp `/usr/share/fonts/MaterialIcons.ttf`
  (`fonts.google.com/icons`), bridge `vui_icon` cho Rust `browser_ui::icon`;
  clipboard nhiều mục, bàn phím hệ thống một nguồn và cỡ chữ hệ thống đã nối
  vào runtime/shell.
- **DOOM QEAPP** (`examples/doom-qeapp-native`): dùng QEN fixed-base
  `0x40000000`, ABS64 data relocations, `read_file` 32 MiB, WAD shareware và
  virtual gamepad.

- **Clipboard & bàn phím dùng chung cho app hệ thống**:
  - `nova-kb`: panel lịch sử clipboard dùng chung cho Files/browser C/browser
    Rust/QEAF; sửa phân trang động (`kb_clip_rows` theo chiều cao panel thật).
  - **Shell VQE 1**: picker clipboard VQE (`screens_chrome.c`) cho Wi-Fi
    (SSID/IP/mask/gateway/DNS) và đổi tên thư mục; mật khẩu Wi-Fi/PIN không có
    nút Clipboard và chặn dán. Toolbar bàn phím VQE hiển thị nút Clipboard.
  - **Files / Browser C**: nút Clipboard trên bàn phím, dán vào ô nhập/editor;
    Files reset picker khi rời mode; browser C dùng chung kho clipboard.
  - **Browser Rust**: long-press văn bản/ô nhập/link/ảnh phát hiện qua JS,
    bôi đen từ hoặc toàn bộ ô nhập, vẽ 2 handle kéo được, menu ngữ cảnh có
    `Dán`; `ctx_sel_start/move/end`, `ctx_paste`, `kb_clip_toggle/action/select`;
    chặn clipboard cho field password/number. FFI `vui_kb_clip_rows`.
  - **`nova-clipboard.c`**: tự tạo `NOVA_STATE_DIR`/`clipboard.d` khi chưa có
    (test host cô lập bằng `NOVA_STATE_DIR`).
- **QEAF runtime v8**: clipboard/IME/font-scale dùng chung; `qeaf_os_services.h`
  được đồng bộ vào `tools/qeaf/include`. `test-host.sh` thêm probe
  `examples/abi8-os-services-qeapp-native` (`ABI8_OK`: clipboard dedup/peek,
  font scale, IME headless trả -1). CodeEditor ABI v8 bỏ bàn phím tự vẽ, dùng
  bàn phím OS, clipboard hệ thống, cỡ chữ hệ thống và long-press handle/menu.
- **Control Center / cử chỉ / phần cứng** (chi tiết [docs/ui.md](docs/ui.md)
  §15.14): viewport clip dưới status bar, layout 2 cột landscape, trả đúng
  màn hình trước đó, threshold/velocity mới, chặn ghost touch; multi-touch
  drop, gesture strip cho browser fullscreen; volume async, brightness clamp,
  torch fallback, BT hard-block, rotation retry/revert, giải phóng DRM buffer.
- **Sửa lỗi phát hiện khi test máy thật (2026-12-16)**: `usb-mode boot` trước
  đây thoát ngay khi mode tether nên sau deep sleep (đã gỡ UDC) USB không trở
  lại. Nay `usb-mode boot` dựng lại gadget tether nếu UDC trống, dừng mọi
  `udhcpd` cũ (applet có comm `busybox-extras`) và xoá lease cũ để Windows
  nhận lại DHCP `192.168.42.2`. Đã rebuild rootfs/boot+recovery, flash qua
  recovery (`VERIFIED`) và kiểm chứng trên violet: unlock/Home, Control Center
  mở/đóng bằng vuốt, slider sáng/âm lượng, theme, đèn pin, xoay 4 hướng,
  Settings + cỡ chữ 100→115→100%, CodeEditor ABI v8 (bàn phím OS gõ `qw`,
  Enter chèn, lưu `.qep`; nhấn giữ Copy `from` vào clipboard dùng chung rồi
  Paste thay từ khác), ABI8 probe (clipboard/font 150%/IME headless), app
  Files vào/thoát bằng home gesture, USB unbind→rebind + DHCP/SSH trở lại.

### Tài liệu

- Thêm/cập nhật: [docs/downloads.md](docs/downloads.md),
  [docs/browser.md](docs/browser.md), [docs/media-libraries.md](docs/media-libraries.md),
  [docs/qeaf.md](docs/qeaf.md), [docs/clipboard.md](docs/clipboard.md),
  [docs/keyboard.md](docs/keyboard.md), [docs/ui.md](docs/ui.md),
  [docs/nova-browser-c-updates.md](docs/nova-browser-c-updates.md).
- Nhật ký này thay cho ghi chú rải rác trong các tài liệu cũ.

---

## ABI v7 — Timer + app-private storage (2026-12-15)

- Thêm `qeaf_app_api_v7`: `write_file`, `list_dir`, `remove_file`, `now_ms`
  (giữ nguyên 15 field v6; v6 nhận bảng v6, v7 nhận bảng v7).
- Export tuỳ chọn `on_tick(handle, now_ms, dt_ms)`; runtime gọi ~16 ms/lần.
- Storage giới hạn trong `<app-dir>/data/`; chặn `..`/absolute/backslash/
  symlink escape; write tối đa 1 MiB, ghi temp + rename; `qeaf-install` giữ
  `data/` khi cài lại.
- `qeaf_time.h` / `qeaf_storage.h`; mẫu
  `examples/abi7-timer-storage-qeapp-native/`.
- `qeaf-sim.exe` prebuilt vẫn **v6-only**; v7 chạy trên `qeaf-run` hoặc
  simulator build từ source.

## ABI v6 — Material UI helpers

- Thêm `measure_text`, `draw_text_ex`, `fill_rounded_rect`, `draw_elevation`
  (tổng 15 field sau các prefix v2–v5).
- Thang chữ Material, vẽ nền glyph theo từng ô, rounded/elevation pixel-identical
  giữa host và máy; canvas logic 720×1560 (landscape 1560×720 qua manifest).

## ABI v5 / v4 / v3 / v2 (tóm tắt tương thích)

- **v5**: `layout_split_weighted` (chia tỉ lệ kiểu flex-grow).
- **v4**: `draw_text_weighted` (trọng lượng nét chữ).
- **v3**: `blit_pixels` RGB565, `read_file_part`.
- **v2**: prefix nền tảng `log_utf8`, `draw_text`, `request_permission`,
  `read_file`, `free`.
- Mọi module v2–v6 vẫn nhận bảng v6 khi chạy trên runtime mới.

---

## Bản build mới nhất (2026-12-17)

| Ảnh / binary | Kích thước | SHA-256 |
|---|---:|---|
| `out/boot-novalinux.img` | 45.486.080 | `ade5c8ed58d01ba2b52f11762d77d05a2b0d9b5564f646d1e2bde5ee18592816` |
| `out/recovery-novalinux.img` | 24.584.192 | `9270b809a7c510f26d424675d8fa82a60258902d4aa04db8c9a63c69b2149aef` |
| `/usr/bin/nova-shell` (trong initramfs) | 1.844.320 | `9d9d433488d786c223ff99ee738da2bf94878b33a6370ebbc3bbea59a32fd206` |
| `/usr/bin/qeaf-run` (trong initramfs) | 991.360 | `990dab1e30257e2953ee0dfe74cde70492ed881abbd3d30f0b779eb2f9439e81` |
| `/usr/bin/nova-files` (trong initramfs) | 925.888 | `bd2de5e96f73e1ecde3313c29c2b80f543a7dc6421332a085a3461158b95909f` |
| `/usr/bin/nova-gallery` (trong initramfs) | 860.320 | `ec3f863756cd02f692993e07ae4f678ae97b6625189f8aab58ad05676bd40360` |
| `/usr/bin/nova-music` (trong initramfs) | 794.832 | `cd0d0134a86fafddd1cbe4c5e84b296dff903348ae22182706036f8b80141da3` |
| `/usr/bin/nova-music-player` (trong initramfs) | 1.518.608 | `1af92b74f14480228f6d9ef7eb451dff9af4b122a3d9c1074580a091fbca1b62` |
| `/usr/bin/nova-video-bin` (trong initramfs) | 686.056 | `cb5f16f68841818f7cde1d28c92dadf398ae1d0a585fcf4b14e3c9279cc207da` |
| `/usr/bin/nova-browser` (trong initramfs) | 1.780.768 | `562e4b4b34a6b117bad82d648d0bcd5a9a38e550db1f9abba6002913133e03f9` |
| `/usr/bin/nova-browser-c` (trong initramfs) | 1.843.560 | `46cd8a261b6e7dc11770b2ea33fc9e6107e7f37a9c76a94e97d6ed8d9e28a786` |
| `/usr/bin/nova-calendar` (trong initramfs) | 794.736 | `38a2c8b59d9b89726361a8580a32ef08e6aaa6a72a841e2813c32b4ab3333080` |
| `/usr/bin/nova-weather` (trong initramfs) | 794.704 | `eb1b530e48edf8685b69d8f06aaffbaed82172e3e16e8069a3cad0afd5250cb1` |
| `/usr/bin/nova-camera` (trong initramfs) | 925.888 | `f0eaa06f88d3e1cae63b79d6710430704ae63b3449b4f5391622045576091e53` |

Ảnh này chứa toàn bộ thay đổi ABI v8, clipboard/bàn phím dùng chung,
Control Center overlay + thẻ media động + nền phủ opaque theo theme +
cache vuốt mượt, **chuẩn hóa cử chỉ đa hướng/xoay màn hình** và các sửa
lỗi trước đó; đã flash qua recovery (`VERIFIED`) và test trên máy.

## Bản build mới nhất (2026-12-16)

| Ảnh / binary | Kích thước | SHA-256 |
|---|---:|---|
| `out/boot-novalinux.music-app.img` | 45.420.544 | `0ccaba55d14d9f9ee881dc32a282ce2620b1746b857a677d599af84dac84949f` |
| `out/recovery-novalinux.music-app.img` | 24.584.192 | `6806caef928a2dcef3be8c5773abc87f9ec01c43ba3dacd7a92c01de76c65706` |
| `/usr/bin/nova-music` (trong initramfs) | 794.736 | `7a602077f59c65e32e12a9e4bbf1a72b1ae54376804bfee19498f01bc27fbeed` |
| `/usr/bin/nova-gallery` (trong initramfs) | 860.304 | `ee056ad941db3a6eff046b2772fb17b6d0c0bb49b83cf7f23ad4d94c9024f13c` |
| `/usr/bin/nova-browser` (trong initramfs) | 1.715.216 | `3031db97c3fb08b22dcc65b3ee569663f3a4b02cf17407cf532d31d7ee86b765` |

Các ảnh `boot-novalinux.*.img` trước đó (`youtube`, `browser-ui`, `gallery-ui`,
`download-manager`, `music-ui`) là mốc lịch sử; ảnh **music-app** ở trên là ảnh
mới nhất và gồm toàn bộ thay đổi ABI v8, download manager, Browser, Gallery,
Music.

**Chưa flash / chưa test trên thiết bị thật** tại thời điểm ghi (không có thiết
bị ADB kết nối). Ảnh chỉ mới được build và kiểm tra initramfs/lzma; cần test
trên máy trước khi phát hành.

Ghi chú 2026-12-16 (sau ảnh music-app): các thay đổi Control Center, clipboard
picker/thanh bàn phím, QEAF ABI v8 overlay và CodeEditor ABI v8 mới được build
và kiểm tra ở mức host/aarch64 (`tools/build-ui.sh`, `tools/qeaf/test-host.sh`,
`tools/shell/preview.sh`) — **chưa đóng gói lại ảnh boot/initramfs và chưa
flash**; cần rebuild image theo `docs/novalinux.md` trước khi test máy thật.

## Bổ sung Nova AI — mở từ shell (2026-12-18 22:30 UTC+7)

- Đính chính entry “Nova AI” (21:50): sau đó đã dựng **toàn bộ `nova-shell`**
  bằng zig (`88a3c2a1…`, 1.219.560 B) và hot-swap lên máy (pid 12523); xem
  `CHANGELOG/2026-12-18.md` mục “Đính chính & bổ sung entry Nova AI 21:50”.
- Kiểm chứng trên máy: shell `state` liệt kê `19 ai Nova AI @builtin`; chạm tile
  Home trang 2 (~420,290) và tile **Nova AI** trong Control Center (~663,1677)
  đều mở `/usr/bin/nova-ai`; trong app gõ `pin` → `battery` qua MCP (`ms=41`)
  → “Pin: 2% (đang sạc), nhiệt độ 28.1°C, 4.43 V.”
- Chưa chạy `build/make_rootfs.sh`, `build_boot.sh`, `build/make_recovery.sh`
  cho các thay đổi Nova AI và **chưa flash** (rootfs là initramfs nên hot-swap
  mất sau reboot); cần xác nhận người dùng trước khi rebuild/flash.
- Cùng ngày ZCode agent hot-swap `/usr/bin/nova-shell 06b08492…` (sửa font
  Recent, có chứa builtin `ai`); các xác nhận flash cũ chỉ áp dụng bản
  `e996712a…`/`75277cf5…`, cặp ảnh mới nhất `bd60cc5a…`/`8343896e…` chưa flash.


## Nova AI — trợ lý giọng nói: mic + loa (2026-12-18 23:40 UTC+7)

- **Loại:** lớn (module giọng nói mới trong app + helper route âm thanh + overlay binary + script build)
- **Yêu cầu:** “ở Control Center có menu trợ lý AI hãy nối với Nova AI để gọi
  Nova AI thêm hỗ trợ giọng nói và mic, loa dùng drive từ
  `D://os-system//REDMI-NOTE-7-PRO//drives`”.
- **Phạm vi:** `tools/nova-ai/{ai_voice.h,ai_voice.c}` (mới), `tools/nova-ai/main.c`,
  `rootfs-overlay/usr/bin/nova-audio-route` (mới),
  `rootfs-overlay/usr/bin/whisper-cli` (mới, 2.197.648 B), `build/make_rootfs.sh`,
  `docs/{nova-ai.md,audio.md,HARDWARE_AUDIT.md}`, `tmp/nova/build_ai.sh`.
- **Nối Control Center → Nova AI:** đã có sẵn (feature `A_ASSIST` → `app_find("ai")`,
  tile **Nova AI** trong Control Center tâm ≈ 663,1677); phiên này xác nhận lại
  trên máy: chạm tile mở `/usr/bin/nova-ai` pid mới. Không đổi shell.
- **Phần cứng (tham chiếu `REDMI-NOTE-7-PRO\drives`, cây Rust `no_std` của
  violet — chỉ đọc tên control/path, không link vào LinuxViolet):**
  - `drv-audio/tas2563.rs`, `lpass.rs`, `wcd9375.rs`, `soundwire.rs` +
    `mixer_paths_idp.xml` → `nova-audio-route`:
    - `speaker`: `PRI_MI2S_RX Audio Mixer MultiMedia1 On`,
      `PRIM_MI2S_RX Channels One`, `SampleRate KHZ_48`, `Format S16_LE`,
      `Configuration 0`, `Amp Output Level 0` (aux codec `tas2563.3-004c`).
    - `mic`: `TX DEC0 MUX SWR_MIC`, `TX SMIC MUX0 ADC0`, `ADC1_MIXER Switch On`,
      `TX_CDC_DMA_TX_3 Channels One`, `TX_AIF1_CAP Mixer DEC0 On`,
      `MultiMedia1 Mixer TX_CDC_DMA_TX_3 On`, `ADC1 Volume 8`,
      `TX_DEC0 Volume 84` (gain 15/110 bị clip → hạ; `TX SMIC MUX0` sót `ADC2`
      gây ghi im lặng).
    - Chỉ gọi lại `/usr/bin/audio-route` (tai nghe + `volume-set`, ≈ 4,5 s) khi
      `HPHL_RDAC Switch` chưa `On`.
  - Sự thật mới: TAS2563 **đã là** aux codec của card `sm6150idpsndcar` (DAI
    `PRI_MI2S_RX`, kcontrol `Configuration`/`Amp Output Level`/`Program`/
    `Calibration`) — trước đây audit ghi BLOCKED; WCD937x AMIC1 ghi được
    (`arecord -D hw:0,0 -f S16_LE -r 16000 -c 1`) — trước đây UNKNOWN.
  - `aplay -D default` gần như im (softvol `SoftMaster` 99 khi mở im lặng,
    loopback peak 44) → pipeline phát thẳng `hw:0,0`, biên độ espeak tính từ
    `media` trong `/opt/state/volume_state` (`amp = 15 + vol*185/100`).
- **Engine giọng nói (offline, trên máy):**
  - STT: `whisper.cpp` 1.7.6 static zig (`/usr/bin/whisper-cli`, sha256
    `b7ece91af71e019d0c93dc9a613d10667efee0bf653726d4f0d171187dd8b866`) +
    `/opt/model/ggml-base-q5_1.bin` (59,7 MB, bền trên `/opt`) — ưu tiên hơn
    `tiny-q5_1` (32,2 MB, kém chính xác).
  - TTS: `espeak-ng 1.52.0-r1` + `pcaudiolib 1.3-r0` (Alpine community; cài
    trên máy RAM, data 19,2 MB), giọng `vi -s 150`, xuất WAV rồi
    `aplay -q -D hw:0,0`.
- **Ứng dụng (`nova-ai`):**
  - `ai_voice.c` (896 dòng): luồng worker riêng, ghi `arecord` 16 kHz mono 5 s
    (chạm mic lần nữa dừng sớm), **cổng im lặng** (`ms < 300 || peak < 80 ||
    rms < 12.0` → “Không nghe rõ, thử lại.”), `whisper-cli -l vi -nt -np -t 6
    -bs 1 -bo 1 --prompt "Pin, Wi-Fi, Bluetooth, tệp, thư mục, danh sách, cài
    đặt, ứng dụng, ngày giờ, nhiệt độ."`, đọc câu trả lời qua espeak-ng (cắt
    câu trả lời dài > 420 ký tự / ≥ 4 dòng thành “Đã xong. Kết quả khá dài,
    mời bạn xem trên màn hình.”), ngắt lời khi chạm mic lúc đang nói.
  - UI `main.c`: nút **mic** trong thanh nhập (trái nút Gửi, tâm ≈ 747,2076;
    màu theo trạng thái), nút **loa** trên header (trái pill Agent, tâm ≈
    612,173; lưu `/opt/state/ai_tts`), dải trạng thái giọng nói 38 dp phía
    trên thanh nhập.
  - Debug: `voice start|stop|cancel|tts on|tts off|say <text>|send <text>`;
    `dump` thêm `voice=state=… tts=… ready=… rec_ms=… msg=…` + `voice_text=…`.
- **Build:** zig `tmp/nova/build_ai.sh` (thêm `ai_voice.c`,
  `tools/ui-kit/nova-home-indicator.c`, `nova-scroll.c`) → `tmp/zigbuild/nova-ai`
  **273.688 B**, sha256 `6b90fbfe8917ed6e7ab79a71fa5f01d48e6840be8c097766608cfb76752bb061`.
  `build/make_rootfs.sh`: overlay `usr/bin/nova-audio-route` (strip CR,
  `chmod +x`, manifest), `usr/bin/whisper-cli` (chmod +x, manifest),
  `AUDIO_COMMUNITY` thêm `espeak-ng-1.52.0-r1.apk` + `pcaudiolib-1.3-r0.apk`,
  `AUDIO_MAIN` thêm `libgcc-15.2.0-r9.apk` + `libstdc++-15.2.0-r9.apk`, manifest
  thêm `usr/bin/nova-audio-route usr/bin/whisper-cli usr/bin/espeak-ng`;
  `nova-ai` gcc block và `tools/build-ui.sh` đã có `ai_voice.c`.
- **Kiểm chứng trên máy (hot-swap, RAM):**
  - TTS: `voice say …` → `state=3` → loopback peak 8306 / rms 386.
  - Vòng đủ: `voice start` + phát mẫu “Pin còn bao nhiêu phần trăm?” → STT
    ~12 s → `tool battery (mcp=1 ms=42)` → trả lời “Pin: 2% (đang sạc), nhiệt
    độ 25.5°C, 4.43 V.” → đọc lên loa → `state=0`.
  - Nút: chạm loa (612,173) đổi `/opt/state/ai_tts` 1→0→1; chạm mic
    (747,2076) → `state=1 rec_ms=1161` → `state=2`; phòng yên tĩnh →
    `state=4` “Không nghe rõ, thử lại.”, `msgs=0`; `voice cancel` dừng ngay.
- **Chưa bền / chưa flash:** các thay đổi giọng nói chỉ ở RAM + repo; chưa
  chạy `build/make_rootfs.sh` / `build_boot.sh` / `build/make_recovery.sh` và
  **chưa flash** (cần xác nhận người dùng). Ảnh boot `371e57eb…` / recovery
  `bd555733…` (ZCode, 22:55–22:59 UTC+7) dựng **trước** phần giọng nói. Không
  commit/push.

## Bổ sung Đèn pin dùng chung — `org.novalinux.flashlight` (2026-12-19 00:08 UTC+7)

- Port `drv-power::flashlight` (PM6150L, SPMI slave 5/0xd300) sang thư viện C `tools/ui-kit/nova-flashlight.h/.c`, package `novalinux-flashlight-0.1.0.vqe` (`lib/libnova-flashlight.a`) trong bundle `org.novalinux.osui`; bật `led:switch_0/1` để đèn sáng thực, 3-bit level, loại trừ Torch/Flash, derate nhiệt `pm6150l-tz` 1000/500/200 mA tại 60/80 °C, fault bits; tích hợp Control Center/màn hình khóa (`shell_torch`/`shell_torch_poll`/`torch_on`), `nova-hw torch`, `make_rootfs.sh`/QEAF/Rust build; tài liệu `docs/flashlight.md`.
- Kiểm thử: host + static aarch64 trên máy thật `FLASHLIGHT_TEST_PASS`; `nova-hw torch on/450/off` xác nhận `switch_0/1` bật/tắt và điện áp pin tụt/hồi (4426240→4332035→4426629 µV); `bash tools/shell/preview.sh` rc=0; `tools/qeaf/build.sh` rc=0; VQEAFEngine `test_vqe_packages.py` **22/22 OK** (44 gói dist, bundle chính 42 payload); mirror `.vqe` + simulator header synced. Chi tiết xem `CHANGELOG/2026-12-19.md`.
- Hot-swap thiết bị: 12 `.vqe` + `installed.json`/`SHA256SUMS.txt` + `nova-shell f6b5bed5…`, `nova-hw 9a192d85…`, `nova-ai ab4c82b6…`, `nova-mcp` (atomic, không kill app); shell đang chạy giữ inode cũ.
- Build ảnh **chưa flash** (cần xác nhận mới): `out/boot-novalinux.img` 47.063.040 B — sha256 `0acead7d7ede0ff5e1cdd381ec2f59d996024a4f33ae91eccbe9b0658f85db59`; `out/recovery-novalinux.img` 24.584.192 B — sha256 `2095c2884264aa8671fcea1583a8abfdd506162ccedc10040f39a0aea932cf8f`; initramfs `83792435754e534dbc2bbbaec49d355d5f4881327b2b8f17b84c3e8bf6632c6c`. Bản đã flash gần nhất vẫn là `e996712a…`/`75277cf5…`.
- Ghi chú build: lần build rootfs đầu lỗi link `nova-ai` do `tools/nova-ai/ai_voice.c` được agent khác thêm đồng thời; đã bổ sung `$NAI/ai_voice.c` vào `build/make_rootfs.sh` + `tools/build-ui.sh`, rebuild rc=0. Không commit/push.

## Sửa màn hình trắng khi mở app — splash + tải dần (`nova-ui` / `qeaf-run`) (2026-12-19 00:54 UTC+7)

- **Nguyên nhân & sửa:** `nova-ui` prefill scanout bằng nền theme thay vì trắng + thêm `nv_splash_draw()` (render thử host 15,3 ms, CPU điện thoại thật 9,1 ms); launch card shell đổi sang màu nền theme; app hệ thống C gọi splash trước load/scan, Files/Gallery/Wallpaper tải thumbnail dần qua hàng đợi; Rust `browser_ui::splash()` cho browser/music/video; `qeaf-run` vẽ splash OS trước `qen_load/create/start` và giữ tới frame thật đầu tiên (`qeaf_host_has_frame()`), dọn display khi lỗi sớm. Tài liệu `docs/app-startup.md`.
- **Kiểm thử:** host/device `splash_ms` 15,3/9,1 ms; `shell/preview.sh` + `files/preview.sh` + `qeaf/build.sh` rc=0; VQEAFEngine 22/22 OK (12 gói OS, mirror + simulator header synced); `qeaf-run` headless CodeEditor trên máy thật rc=0; rootfs/boot/recovery build rc=0. Chi tiết xem `CHANGELOG/2026-12-19.md`.
- **Deploy / ảnh:** đã hot-swap atomic 12 `.vqe` + 16 binary (shell `9a6b9e6a…`, files `befe3898…`, gallery `eac812b2…`, qeaf-run `9330f2cf…`, browser `5e175e41…`, …); máy có reboot giữa phiên nên đã deploy lại đủ bộ; shell pid 699 vẫn inode cũ. Ảnh **chưa flash** (cần xác nhận mới): boot `3c56afc52734cda623efe8c5ed3886316cd9866f204a50e3b3298a11de6ef54c` (55.435.264 B; initramfs `7d4dfc9c…` 35.867.786 B), recovery `95e6393bc7efbd32e8cda9b0fd51e6614703dbe12752ef93ecae51eaa741b205` (24.584.192 B). Lưu ý initramfs lần này cũng gồm thay đổi đồng thời của agent khác về voice/llama/espeak.
- **Chưa test:** chưa mở app bằng cảm ứng trên máy do đang có Camera foreground; cần kiểm tra sau restart/reboot/flash. Không commit/push.

## Face ID & Mật mã trong Cài đặt (2026-12-19 01:54 UTC+7)

- **Tính năng:** thêm Cài đặt → Bảo mật → **Face ID & Mật mã** (`tools/shell-vq/screens_faceid.c`): trạng thái Face ID, tạo/đặt lại Face ID, công tắc Mở khóa điện thoại / Tự động điền mật khẩu, thiết lập diện mạo thay thế, đổi/đặt mật mã 4 số, danh sách ứng dụng dùng Face ID, cài đặt truy cập (yêu cầu Face ID khi mở ứng dụng, tự động khóa lại). Màn hình khóa quét Face ID tự động (PIN fallback), app được bảo vệ có màn hình xác thực trước khi mở. Tài liệu `docs/face-id.md`.
- **Lưu ý:** máy chưa có pipeline nhận diện khuôn mặt khả dụng nên provider Face ID là cục bộ mô phỏng (token trong `/opt/state/faceid_*`) + mật mã fallback; `Tự động điền mật khẩu` mới lưu công tắc.
- **Kiểm thử:** `SHELL_FACEID_TEST=1` → `FACEID_HOST_TEST_PASS fails=0`; `tools/shell/preview.sh` rc=0 với preview `shell-faceid*.png`, `shell-lock.png`, bản landscape; build rootfs/boot/recovery rc=0; chi tiết ở `CHANGELOG/2026-12-19.md`.
- **Deploy / ảnh:** hot-swap `/usr/bin/nova-shell 55742beb…` (shell pid 699 giữ inode cũ; `nova-camera` chiếm foreground, chưa test cảm ứng). Ảnh **chưa flash** (cần xác nhận mới): boot `2e5f79be43ec93b64bdc33e51cd36e3df99d2b2e8f05496fbb60fa2e96ddd95f` (55.447.552 B; initramfs `3a5bc50a…` 35.879.545 B), recovery `2b2c31929a3de1383f4da8ca7f8d7a4de3315a13d5fa899c3db5f10feeaa05c0` (24.584.192 B). Không commit/push.

## Flash qua recovery bản Face ID + sửa giới hạn ramdisk (2026-12-19 06:05 UTC+7)

- **Sự cố & sửa:** image đầu tiên (boot 55,45 MB, initramfs 35,88 MB) flash `VERIFIED` nhưng máy rơi vào fastboot do bootloader giới hạn ramdisk; khôi phục tạm bằng `fastboot flash boot boot-novalinux.music-app.img` rồi prune `espeak-ng-data` chỉ giữ `en_dict` + `vi_dict` + core/voices trong `build/make_rootfs.sh` → boot 48,96 MB / initramfs 29,39 MB.
- **Kết quả:** flash lại qua recovery, cả hai ảnh đều `VERIFIED ... written and read back byte for byte`; reboot vào hệ thống mới (`nova-shell 55742beb…`, 12 `.vqe`), dọn `/opt/*.img`. Chi tiết hashes ở `CHANGELOG/2026-12-19.md`.
- **Ảnh đã flash:** boot `cddabf7fef782141722369fa706a1000e7f3d88198c0fff8c75cb587bcb6b77f` (48.959.488 B); recovery `3fdf9a8f69fa7485c0f30ad59e4fe70e1b3eb0b006f92b88f4c9e10514915a7d` (24.584.192 B). Không commit/push.


## Lộ trình trình duyệt Rust `novabrowser` (2026-12-19 06:20 UTC+7)

- **Loại:** tài liệu kiến trúc (chưa code) — lộ trình 4 phase có Exit Gate cho
  trình duyệt Rust sạch của NovaLinux, không Chromium/Blink/V8, không
  Firefox/Gecko.
- **Tệp mới:** `docs/NOVABROWSER_ROADMAP.md` (756 dòng); thêm link vào
  `docs/README.md`.
- **Nội dung:** bối cảnh hiện trạng (`tools/browser-rs` đang dùng Chromium 158
  trong `/opt/chromeroot` qua CDP → vi phạm ràng buộc mới; `novabrowser` là
  workspace mới tách hoàn toàn, `nova-browser` giữ nguyên tới khi có quyết
  định chuyển giao); bảng tổng quan 4 phase (0 Shell & Net Stack; 1 Embed &
  Render Core — đánh giá Servo vs Blitz; 2 Sandbox & Storage; 3 Tích hợp sâu
  NovaLinux OS); ma trận phụ thuộc crate; cấu trúc thư mục + `Cargo.toml`
  workspace gợi ý; prompt con copy-ready cho Phase 0; 5 câu hỏi chốt cấu hình
  (mục tiêu web, nền tảng build, JS/Wasm, compositor protocol, media codec).
- **Ràng buộc thiết bị đưa vào lộ trình:** app sở hữu DRM/KMS fullscreen (không
  compositor/WM), rootfs không có Mesa/Vulkan/GLES (kgsl only) → CPU raster,
  không wgpu trên violet; cross-build aarch64 bằng `aarch64-linux-gnu-gcc-12`
  + `crt-static` trong WSL; đóng fd 3..1024 cho tiến trình con; RTC 1970 tới
  khi NTP → TLS cần báo “Đồng hồ chưa đồng bộ”; kernel 4.14 chưa rõ
  seccomp/userns → Phase 2 probe trước; cấm font pixel, ưu tiên Google Fonts.
- **Chưa làm:** chưa tạo `tools/novabrowser/`, chưa sửa `browser-rs`/shell/
  rootfs, chưa build/flash; chưa có quyết định cho 5 câu hỏi cấu hình (chờ
  người dùng trả lời trước khi chạy prompt Phase 0). Không commit/push.

## Đồng bộ SDK/ABI/thư viện mới từ VQEAFEngine (2026-12-19 06:24 UTC+7)

- **SDK/ABI:** ABI runtime giữ nguyên v2–v9 (không thêm ABI v10); 9 header hợp đồng runtime đã khớp byte-for-byte; mirror đủ **34 header** VQEAFEngine (`framework/application_api`, `framework/render`, `libs/qeafjson`) vào `tools/qeaf/include/`, bổ sung thư viện mới `haptic`, `visual-feedback`, `cellular`, `audiofy`, `permissions`, `volume`, `fonts`, `render`, `json`, `http/http2`, ... (header-only, không thêm dịch vụ runtime).
- **Tool/docs:** thêm `tools/qeaf/check-headers.sh` (audit byte mirror + compile freestanding x86_64/arm64); `make-qen.py` dùng `-isystem` cho header SDK; sửa fixture ABI8 host test theo manifest x86_64; thêm `docs/qeaf-libraries.md`; cập nhật `docs/qeaf.md`, `tools/qeaf/README.md`, `docs/SECURITY_DESIGN.md`.
- **Kiểm chứng:** `check-headers.sh` → `HEADERS_OK (34 headers, x86_64 + arm64)`; build app mẫu visual-feedback/cellular/audiofy thành công; `test-host.sh` → `TEST_HOST_RC=0` (`ABI7_OK`/`ABI8_OK`/`ABI9_OK`...). Chi tiết ở `CHANGELOG/2026-12-19.md`; **không rebuild/flash**, không commit/push.

## Quyết định đổi lộ trình trình duyệt: Fork Gecko/Firefox → NovaBrowser (2026-12-19 06:25 UTC+7)

- **Yêu cầu:** người dùng chọn “trình duyệt web theo mã nguồn mở của Firefox”
  / **Fork Gecko/Firefox** (trả lời câu hỏi chốt engine), thay cho ràng buộc cũ
  “không dùng/fork Firefox/Gecko”; ràng buộc **không Chromium/Blink/V8** vẫn giữ.
- **Tệp mới:** `docs/GECKO_BROWSER_ROADMAP.md` — lộ trình NovaBrowser (Firefox
  fork) cho NovaLinux; `docs/NOVABROWSER_ROADMAP.md` đánh dấu **đã thay thế**
  (giữ làm phương án Rust sạch); cập nhật `docs/README.md`.
- **Nội dung lộ trình Gecko:**
  - Hệ quả: mã nguồn C++/Rust/JS (MPL-2.0, không còn Cargo workspace thuần
    Rust); dùng Necko/SpiderMonkey/Gecko/SQLite/e10s của Firefox; tôn trọng
    thương hiệu Mozilla (tên/icon **NovaBrowser**, không dùng chữ/logo Firefox).
  - Phát hiện khoá: NovaLinux **không có X11/Wayland/compositor** và GPU chỉ
    kgsl (không Mesa/GLES/Vulkan) → việc khó nhất là **display bridge** CPU +
    input, không phải Gecko; rootfs Alpine 3.25 aarch64 musl + `/opt` 106 GB +
    tiền lệ `/opt/chromeroot` → dùng `/opt/geckoroot` + gói Alpine
    `firefox`/`firefox-esr` (kiểm APKINDEX ở Phase 0) hoặc fork source theo
    Alpine aports.
  - 4 phase + Exit Gate: **P0** Feasibility & Display Bridge (Xorg fbdev +
    libinput thử trước; weston pixman/compositor wl_shm kế; không build source,
    chỉ khảo sát; đo khởi động/thời gian mở trang/RSS/CPU/cuộn; gõ URL bằng
    bàn phím ảo); **P1** Gecko fork build pipeline & NovaBrowser (L2 source
    fork theo ESR + patch queue/branding/policies, hoặc ADR chốt L1 nếu không
    build được); **P2** tích hợp OS/input/bảo mật (tile + `job_aware`, bàn phím
    OS Telex, clipboard, download, font tiếng Việt + giấy phép, Reader/Offline,
    ETP/mixed content, probe sandbox e10s); **P3** tối ưu, quy trình sync ESR,
    cutover khỏi `nova-browser` (Chromium) + rollback, flash khi có xác nhận.
  - Mức fork L1 package-fork / L2 source fork / L3 deep fork; cấu trúc
    `tools/gecko/{source.lock,mozconfig,patches,branding,policies,prefs,scripts}`
    + `tools/display-bridge/{xorg,wayland,input}`; prompt con Phase 0 copy-ready;
    5 câu hỏi chốt cấu hình (mức fork, display backend, ESR/nguồn, phạm vi UI,
    codec + bàn phím ảo).
- **Chưa làm:** chưa code/tạo `tools/gecko` hay `tools/display-bridge`, chưa
  tải gói Firefox, chưa sửa shell/`browser-rs`/rootfs, chưa build/flash; chờ
  người dùng trả lời 5 câu hỏi (hoặc xác nhận mặc định) rồi chạy prompt Phase 0.
  Không commit/push.

## Icon Wallpaper mới (VPEPixel) và gỡ ứng dụng YouTube (2026-12-19 07:02 UTC+7)

- **Icon:** `icon_wallpaper()` trong VPEPixel `tools/make_nova_app_icons.py` (tile lavender pastel + khung ảnh glossy + trời/mặt trời/núi) → `wallpaper_128.vpe`/`wallpaper.png` → `tools/launcher/icons/nova_app_icons.h` (23 icon, có `ac_wallpaper`); shell dùng tile màu ở Home/Apps/Dock/Recents.
- **Gỡ YouTube:** xoá `rootfs-overlay/usr/bin/nova-youtube` + `docs/youtube.md`; bỏ tile builtin, launch/`job_aware`, tint/icon map, AI app list và `chmod` rootfs; cập nhật README/browser/docs/ui. Website youtube.com vẫn mở được qua trình duyệt.
- **Kiểm chứng:** VPEPixel full regen `VPE_RC=0` (23 tile + sheet); `gen_color_icons.py` 23 icons; `tools/shell/preview.sh` `PREVIEW_RC=0`; build static aarch64 `nova-shell`/`nova-ai`/`nova-mcp` OK. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa build/flash, chưa commit/push.

## Tích hợp driver/firmware `REDMI-NOTE-7-PRO/drives` vào OS (2026-12-19 07:36 UTC+7)

- **Vendor + bridge:** `tools/drives-rs/` chứa 19 crate Rust `no_std`, docs gốc và crate mới `drv-os` (`hal` 27 feature đối chiếu Linux `/dev`/`/sys`/`/proc`, firmware ELF/MDT/BDF + manifest, NMEA/SMS/IR/QMI codec, battery/charger/rotation/cpufreq/storage model, C FFI + `qeaf_drives_api()`), CLI `nova-drives` (`--json`, `serve` NDJSON), `include/nova_drives.h` + `libnova_drives.a`.
- **OS:** `build/make_rootfs.sh` build/cài `/usr/bin/nova-drives`; docs `docs/drives.md`, `docs/DRIVER_STATUS.md`, `docs/qeaf-libraries.md`, README/docs index; `.gitignore` target.
- **Kiểm chứng:** 294 test workspace pass; `test-host.sh` → `FFI_SMOKE_PASS`, `DRIVES_OS_HOST_OK`; cross-build aarch64 static `nova-drives` 1.125.192 B. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa build rootfs/flash, không commit/push.

### Đính chính build `nova-drives` (2026-12-19 07:47 UTC+7)

- Đổi build sang `aarch64-unknown-linux-musl` + `rust-lld`: `nova-drives` 515.272 B (thay cho bản gnu 1.125.192 B), `libnova_drives.a` 25.613.692 B; `make_rootfs.sh` rc=0, rootfs chứa `/usr/bin/nova-drives`, initramfs LZMA 29.503.946 B. Chưa flash; không commit/push.

## Face ID thật: provider camera `nova-faceid` (2026-12-19 08:11 UTC+7)

- **Provider thật:** `tools/faceid/` + `nova-camera --faceid` + wrapper `/usr/bin/nova-faceid`; backend UVC (`cam.c`) hoặc internal capture command (`/opt/state/faceid_capture_cmd`); face detect YCbCr + template 20×20 `NOVAFACE` cosine + liveness chuyển động; enroll 3 khung/verify primary+alternate; shell chạy job con bất đồng bộ cho enroll/gate/lock, hiển thị nhà cung cấp, không fallback mô phỏng khi đã có template thật, tap để quét lại, PIN luôn dự phòng.
- **Kiểm chứng:** `tools/faceid/test-host.sh` `FACEID_SELFTEST_PASS` + `FACEID_PROVIDER_HOST_OK`; `SHELL_FACEID_TEST=1` `FACEID_HOST_TEST_PASS fails=0`; `tools/shell/preview.sh` rc=0; `make_rootfs.sh` rc=0 (initramfs 29.512.592 B; `nova-camera` 925.880 B + wrapper `nova-faceid`). Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa build boot/recovery, chưa flash; không commit/push.

## Thêm Gỡ Face ID và Gỡ mật mã trong Cài đặt (2026-12-19 08:25 UTC+7)

- **UI/state:** thẻ tác vụ xoá trong Face ID & Mật mã; `Gỡ Face ID` (xác minh PIN → xoá template/alt/apps + session), `Gỡ mật mã` (xác minh PIN → xoá `pin_sha256`, chặn khi còn Face ID); action/glyph `delete` mới.
- **Kiểm chứng:** `SHELL_FACEID_TEST=1` → `FACEID_HOST_TEST_PASS fails=0`; preview `out/vqg-demo/shell-faceid-remove.png`; `make_rootfs.sh` rc=0 (`nova-shell` 2.119.320 B, initramfs 29.512.216 B). Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa flash, không commit/push.

## Build/flash rootfs + boot/recovery và kiểm thử driver/firmware trên máy (2026-12-19 09:04 UTC+7)

- **Driver/firmware:** sửa `drv-fw` parse metadata split `.mdt` (`p_offset` ngoài file `.mdt`) và `drv-storage` CID MDT date JEDEC (`10/2018`); `nova-drives` aarch64 musl 515.240 B sha `6dbaf48a…`; workspace **296 test pass**, `test-host.sh` → `DRIVES_OS_HOST_OK`.
- **Build/flash:** boot 49.082.368 B sha `0733aa43…`, recovery 24.584.192 B sha `3c20cef9…`; flash qua recovery `VERIFIED`, boot `violet-linux`.
- **Test trên máy:** `adsp.mdt`/`modem.mdt` verify `ok:true` 28 segment; `wlanmdsp.mbn` ELF32, `bdwlan.bin` version 67371009; storage `month=10 year=2018`; GNSS/SMS/IR/QMI/charger/rotation/cpufreq/restart-reason/serve pass; HAL 27 feature (11 READY/10 DEGRADED/5 FAILED/1 DEFERRED) đúng evidence; Face ID selftest pass, status `no_camera_driver`. Chi tiết ở `CHANGELOG/2026-12-19.md`; không commit/push.

## Màn hình khởi động thành terminal nền đen, chống nhấp nháy, log driver lúc boot (2026-12-19 09:48 UTC+7)

- **Boot UI:** `nova-boot` thành terminal nền đen font `DejaVuSansMono.ttf` (343 KB thay Ubuntu 1,07 MB), marker màu `[ OK ]`/`[WARN]`/`[FAIL]`/`[DEF ]`/`[INFO]`, footer kết nối + `[ OK ] Hoàn tất`; bỏ animation/spinner.
- **Chống flicker:** double DRM dumb buffer + `PAGE_FLIP` + `WAIT_VBLANK` (fallback copy + `DIRTYFB`), chỉ vẽ khi log/status/ready đổi; trên máy `/tmp/bootui.log` → `nova-boot: drm 1080x2340 double=1 flip=ok`.
- **Driver check:** `/init` chạy `nova-drives hal`, log 27 feature `READY/DEGRADED/FAILED/DEFERRED` + tổng kết vào `/run/boot-log`, lưu `/opt/state/boot-hal.txt`; USB/modem/Wi-Fi/ADSP có marker; `wifi-up.sh` cập nhật log.
- **Bàn giao UI:** shell vào OOBE nếu chưa xong, màn hình khóa PIN/Face ID nếu có mật mã, ngược lại vào Home.
- **Build/flash:** sửa `make_recovery.sh` pipefail (`sed -n '1p'` thay `head -1`); rootfs 29.344.349 B; boot 48.914.432 B sha `a8481395…`, recovery 24.584.192 B sha `4ecf0b0…`; flash qua recovery `VERIFIED`, boot `violet-linux`, log HAL đủ 27 dòng, shell `screen=0 lp=1` màn hình **Enter PIN**. Chi tiết ở `CHANGELOG/2026-12-19.md`; không commit/push.

## Thay splash bootloader QeafdropOS bằng logo NovaLinux Os căn giữa nền đen (2026-12-19 10:20 UTC+7)

- **Xác định:** màn hình vạch cyan trong ảnh là bootloader splash ở phân vùng `splash` (`/dev/mmcblk0p73`): `DDPH\x01` + 4 frame BMP 1080×2160 của QeafdropOS, kernel giữ qua continuous splash tới khi `nova-boot` chiếm DRM.
- **Ảnh mới:** `tools/bootui/make_splash.py` → `out/splash-novalinux.img` (64 MiB, sha `fe6a2fe9…`): nền đen tuyệt đối, căn giữa logo lớn **NovaLinux Os** + dòng **Redmi Note 7 Pro - Violet**, 4 frame tĩnh cùng layout; preview `out/bootui/splash-preview.png`; backup cũ `out/splash-qeafdropOS-backup.img` (sha `713f4bcb…`).
- **Thiết bị:** đã `dd` vào `/dev/mmcblk0p73` (đọc lại khớp sha), reboot lên `violet-linux` bình thường; boot terminal vẫn `double=1 flip=ok`; bàn giao Home (không PIN, `screen=1`) và khóa PIN (`screen=0`) đều hoạt động. Không cần flash lại boot/recovery; không commit/push.

## Phase 0 trình duyệt Gecko/Firefox (NovaBrowser) — chứng minh khả thi trên thiết bị (2026-12-19 10:20 UTC+7)

- **Môi trường:** thiết bị REDMI Note 7 Pro, kernel `4.14.357-openela-perf-ge03e5ba22586-dirty`, Alpine 3.25 aarch64 (musl), 8 CPU, RAM 5.4 GiB; `/opt/geckoroot` **1,3 GB / 254 gói apk** (persistent ext4 `/opt`), cache `/opt/apkcache` 388,6 MB. Gói chính: **firefox-esr 153.8.0-r0** (sha apk `b3d5e602…`), **xorg-server 21.1.26-r0** (`2748aa94…`), xf86-video-fbdev 0.5.0-r6, xf86-input-libinput 1.5.0-r0, gtk+3.0 3.24.52-r0, font-noto 2026.12.01-r0, clang23 23.1.6-r0, weston 16.0.0-r0. Ghi lại ở `tools/display-bridge/source.lock` + `tools/display-bridge/fetch-geckoroot.sh`.
- **Display bridge:** fbdev **thất bại** (`(EE) no screens found`), weston pixman 16.0.0 **thất bại** (`weston_drm_format_array_find_format`); **đạt bằng A′ = Xorg modesetting trên DRM/KMS** với 1 patch (`tools/display-bridge/xorg/patches/0001-modesetting-ignore-non-range-enum-props.patch`, sha `683c6cc4…`) bỏ qua prop BITMASK `topology_control` của MSM; `xrandr --output DSI-1 --mode 1080x2340 --fb 1080x2340` + watcher `xdotool windowsize/windowmove` (log `FIT`) → cửa sổ Firefox kín 1080×2340, không WM, render SWGL/CPU software.
- **Điều khiển & bàn phím ảo:** `nb_helper daemon osk.fifo` tạo uinput `NovaBrowser OSK`/`NovaBrowser Wheel`, `vtouch` (`NovaVirtualTouch`) cho touch thật qua evdev; OSK gõ `Nova 123` vào ô input (PNG 02), `ctrl+l` + `example.com` + Enter → trang `Example Domain` (PNG 03/04). cuộn: wheel 15 nấc đổi **1.291.988 px** rồi **1.382.357 px**, vuốt touch đổi **1.215.922 px** trên trang dài VnExpress.
- **Trang thật HTTPS tiếng Việt:** vi.wikipedia.org (`Việt Nam – Wikipedia tiếng Việt`) và vnexpress.net (`Báo VnExpress…`) hiển thị đủ dấu tiếng Việt + ảnh (PNG 05/06/07); 7 PNG bằng chứng ở `docs/gecko-phase0/`.
- **Lỗi/kỹ thuật:** V4L2 Venus `request_firmware` treo ~145 s lúc khởi động Firefox → sửa bằng `/dev` tối giản trong `harness.sh` (`DEV restricted: … video_nodes=0`); FIFO deadlock khi thoát; Wi-Fi flaky sau reboot (tự hồi sau reboot kế, wlan0 192.168.0.7); proxy prefs dính vào `prefs.js` phải xoá riêng; `MediaDecoder … FATAL_ERR` khi tắt ffmpeg/video (chấp nhận theo Q5).
- **Số đo (sau tinh chỉnh prefs, thời gian tới title / RSS tổng / PSS tổng / CPU):** khởi động 1–2 s; example.com **5 s**, 760 MB (742 MiB) / 491 MiB, idle **2,8 %** một nhân (5 s: 14 ticks); vi.wikipedia **4–5 s**, 931 MiB / 645 MiB, idle ~12 % một nhân (611 ticks/5 s); vnexpress **12 s**, **1,30 GiB (1,42 GB)** / 1,03 GB, idle ~19 % một nhân (988 ticks/5 s). Xorg ~80 MB RSS; firefox-esr 405–540 MB; Web Content 90–573 MB. Budget Phase 0 RSS 600 MB **vượt** ở mọi trang, vnexpress 12 s > 6 s.
- **Khảo sát build L2:** APKBUILD `community/firefox-esr` 354 dòng, `pkgver=153.8.0`, mozconfig `cairo-gtk3-wayland`, lld, `--enable-system-*`, `--enable-official-branding`, bundled ffmpeg/pulse; tarball `firefox-153.8.0esr.source.tar.xz` **768 MiB**; host i7-8750H 12 luồng / 15,8 GB / `C:` trống 244,9 GB, `D:` trống chỉ 5,2 GB, chưa có clang/lld/make → ước 15–25 GB đĩa, 4–8 h, link cần 6–8 GB RAM cạnh llama-server 2,8 GB → giữ **L1** làm nền, **L2** ở Phase 1 khi đủ đĩa/RAM.
- **Gate:** 1 ĐẠT (A′), 2 ĐẠT, 3 ĐẠT, 4 ĐẠT một phần (RSS vượt budget, CPU chấp nhận), 5 ĐẠT khảo sát, 6 ĐẠT, 7 ĐẠT. Chi tiết + bảng số ở `docs/gecko-phase0-report.md`, quyết định điền vào `docs/gecko-decisions.md`; báo cáo ngắn ở `CHANGELOG/2026-12-19.md`. Không build source Firefox, không sửa `tools/browser-rs`, `tools/browser`, `tools/shell*`, `build/make_rootfs.sh`; không flash, không commit/push.

## Log khởi động gõ chậm kiểu hacker + kiểm tra firmware thật lúc boot (2026-12-19 10:58 UTC+7)

- **Boot terminal:** `nova-boot` gõ dần 24 ký tự/24 ms, con trỏ khối xanh, nghỉ 45 ms/dòng; khi ready vẫn gõ nốt hàng đợi rồi mới `[ OK ] Hoàn tất`; `clear_screen` dùng `memset`; `/init` watchdog 30 s. Đo trên máy shell vào ~21,9 s (trước ~15,2 s).
- **Driver/firmware thật:** `/init` chạy `nova-drives hal` (27 feature thật) + `fw verify/inspect`: `adsp.mdt`/`modem.mdt` 28 segment OK, `wlanmdsp.mbn` ELF32 machine 164, `bdwlan.bin` version `0x04040001`, `tas2563_uCDSP.bin` 28.871 B, QCA BT 6 file; log 49 dòng ở `/opt/state/boot.log`, HAL evidence ở `/opt/state/boot-hal.txt`.
- **Build/flash:** initramfs `29.343.278 B`; boot `48.910.336 B` sha `8605fd5b…`, recovery `24.584.192 B` sha `45f3a622…`; flash recovery `VERIFIED`, boot `violet-linux`, bootui vẫn `double=1 flip=ok`. Chi tiết ở `CHANGELOG/2026-12-19.md`; không commit/push.

## Kiểm thử driver/firmware hoạt động & chưa hoạt động, triển khai cập nhật HAL/firmware/CDSP (2026-12-19 11:17 UTC+7)

- **HAL thật:** 12 READY / 11 DEGRADED / 3 FAILED (sensors, gps, fm-radio) / 1 DEFERRED (infrared); sửa probe wifi (`dev/wlan` → DEGRADED, lên wlan0 → READY) và fingerprint (FPC1020 TEE bound → DEGRADED).
- **Firmware/CDSP:** `/init` symlink toàn bộ `/modem/image` vào `/lib/firmware` (thêm cdsp/venus/fpctzapp/goodixfp); bật CDSP `8300000.qcom,turing` → dmesg `Brought out of reset`; verify `cdsp.mdt` 9 segment, adsp/modem 28 segment, wlanmdsp/bdwlan/tas2563/QCA OK; báo missing 5 firmware vendor-only (`a612_zap/rgmu`, `a630_sqe`, `ipa_fws`, `CAMERA_ICP`).
- **Build/flash:** `nova-drives` 515.672 B sha `49987b94…`; boot `48.914.432 B` sha `fadad6cb…`, recovery `24.584.192 B` sha `40f1f97a…`; flash recovery `VERIFIED`, boot `violet-linux`, bootui `double=1 flip=ok`, boot log 57 dòng, wifi READY sau ~86 s. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa commit/push.

## Sửa lỗi NovaBrowser chỉ hiện màn hình đen (2026-12-19 11:12 UTC+7)

- **Nguyên nhân:** `drmmode_ConvertToKMode()` của xorg-server modesetting không điền `kmode->vrefresh` (bằng 0 sau `memset`) → kernel MSM 4.14 so khớp mode DSI theo `fps` (`msm-dsi-display … failed to find mode for v_active 2340 h_active 1080 fps 0 pclk 183257`; `sde_encoder_virt_atomic_check … failed to get mode info, rc = -22`) → `drmModeSetCrtc` trả `EINVAL`; Xorg vẫn vẽ vào shadow FB nên `xwd`/`xrandr` trông đúng còn panel DSI thật không sáng.
- **Sửa:** patch `tools/display-bridge/xorg/patches/0002-modesetting-fill-kmode-vrefresh.patch` (sha `6c0ca23e…`) tính `vrefresh = round(Clock*1000 / (HTotal*VTotal))` = 60 trong `drmmode_ConvertToKMode`; rebuild `modesetting_drv.so` trong chroot `/opt/geckoroot` (sha `41607602…`, bản cũ giữ `.pre-vrefresh` sha `1a2746fb…`); ghi vào `tools/display-bridge/source.lock`; đính chính ở `docs/gecko-phase0-report.md` §9.
- **Kiểm chứng trên máy:** mở NovaBrowser từ tile Home → `xorg-live.log` không còn `(EE) … failed to set mode`, dmesg `[DSI_0] IRQ 443 registered` + `MSM_DRM_BLANK_UNBLANK`, Firefox tới title Wikipedia `1080x2340` + `FIT`; màn hình DSI sáng thật. Chỉ sửa trong `/opt/geckoroot` (persistent `/opt`), chưa flash, không commit/push.

## Gỡ sạch Chromium và trình duyệt Chromium khỏi OS (2026-12-19 11:45 UTC+7)

- **Yêu cầu:** “gỡ sạch Chromium và trình duyệt có Chromium ở os” — gỡ cả trong repo lẫn trên thiết bị; NovaBrowser mặc định vẫn là app Gecko `/opt/apps/novabrowser`.
- **Repo — xoá:** `tools/browser-rs/` (workspace Rust/Chromium: `browser-core`, `browser-download`, `browser-engine`, `browser-ui`, `nova-browser`, `native/vui.c`), `docs/browser.md`, `docs/BROWSER_AUDIT.md`, `docs/downloads.md`, media C cũ `tools/media/nova-video-player.{c,h}`, `nova-video-main.c`, `test-video-player.{c,sh}`; `.gitignore` bỏ `tools/browser-rs/target/`.
- **Repo — cứu crate UI dùng chung:** `browser-ui` (shim C nova-ui, không phụ thuộc Chromium) chuyển thành `tools/media-rs/crates/nova-ui-rs` (package `nova-ui-rs`, lib `nova_ui`), `vui.c` → `tools/media-rs/native/vui.c`, `stb_image.h` → `tools/media-rs/third_party/stb/`; `nova-video`/`nova-music-player` đổi `browser_ui::` → `nova_ui::`; `Cargo.toml`/`Cargo.lock` cập nhật; `nova-media` `ff.rs` `lib_dirs()` bỏ `/opt/chromeroot/usr/lib` → `/opt/ffmpeg/lib`.
- **Repo — FFmpeg & wrapper:** closure `/opt/ffmpeg/lib` (71 file, 71,7 MB) đủ `libavcodec`/`libavformat`/`libavutil`/`libswresample` 9.x; `/usr/bin/nova-video` và `/usr/bin/nova-livewall` (overlay) đặt `LD_LIBRARY_PATH=/opt/ffmpeg/lib:…` + `NOVA_FFMPEG_LIBDIR=/opt/ffmpeg/lib`, kiểm `libavcodec.so.63` rồi exec `nova-video-bin`/`nova-livewall-bin`.
- **Repo — trình duyệt C dự phòng:** `tools/browser/` + QuickJS (không Chromium) build thành `nova-browser-c`; `tools/shell/shell_core.c` (`job_aware`, mapping tile `browser`), `tools/launcher/launcher.c` (action `browser`) trỏ `/usr/bin/nova-browser-c`; `build/make_rootfs.sh` bỏ build `browser-rs`/`nova-browser` và khỏi manifest; `tools/build-ui.sh` xuất `nova-browser-c`; `tools/files/main.c` thư mục tải `/opt/state/Downloads`; `tools/wallpaper/main.c` bỏ `chromeroot`; `rootfs-overlay/etc/asound.conf` sửa comment.
- **Repo — docs:** cập nhật tham chiếu sống sang `/opt/ffmpeg/lib`, `nova-ui-rs`, `nova-browser-c`, NovaBrowser = Gecko (README, docs/README, nova-browser-c-updates, media-libraries, app-startup, ui, wallpaper, audio, audio-volume, media-volume, clipboard, keyboard, os-libraries, scrolling, STATUS_BAR, DRIVER_STATUS, HARDWARE_AUDIT); giữ nguyên phần lịch sử trong CHANGELOG/roadmaps.
- **Thiết bị:** xoá `/opt/chromeroot` (1,4 GB), `/opt/spike_chromium.{sh,log}`, `/opt/state/nova-browser` (chuyển trước 14 `.qeapp` + `TETRIS_egju4g.vxp` sang `/opt/state/Downloads`); `/usr/bin/nova-browser` (binary Rust/Chromium 1.780.752 B) thay bằng symlink → `nova-browser-c` cho shell bản RAM cũ; chép wrapper mới vào `/usr/bin`; bổ sung `/opt/ffmpeg/lib/libavformat.so.63` (3.148.248 B sha `dcbe973d…`, từ Alpine v3.25 `ffmpeg-libavformat-9.1-r0`, khớp `libavcodec` 9.1-r0 sha `2be1b034…` đang chạy) vì closure thiếu file này; `/opt/geckoroot`, `/opt/apps/novabrowser`, `/opt/state/novabrowser-gecko`, `/opt/apkcache`, `/opt/test/nova-browser.c` (bản ELF fallback cũ, không phải Chromium) giữ nguyên.
- **Kiểm chứng:** `ld-musl --list /opt/ffmpeg/lib/libavformat.so.63` resolve 100 % trong `/opt/ffmpeg/lib` (không `chromeroot`, không `not found`); `/usr/bin/nova-livewall still /opt/storage/Wallpaper/27d09c6abc3438dc32e152d19d9a3dc4.jpg /tmp/wall-new4.bmp 400 800` → rc=0 `STILL-OK /tmp/wall-new4.bmp 400x800` sha `a7907a99…` trùng baseline trước khi gỡ. Chi tiết ở `CHANGELOG/2026-12-19.md`; **chưa build rootfs/flash** (thay đổi `/usr/bin` trên máy chỉ nằm trong RAM; cần WSL `build/make_rootfs.sh` rồi flash `boot`/`recovery` khi người dùng xác nhận), không commit/push.

## UI lại bàn phím nhập mật khẩu và ứng dụng Điện thoại theo mẫu Material light (2026-12-19 12:04 UTC+7)

- **Keypad dùng chung:** `tools/shell-vq/keypad_ui.c` — nền trắng ấm, pill trắng bo tròn + shadow, số lớn + chữ nhỏ (voicemail/ABC…), gọi xanh, dialpad dots, backspace.
- **Mật khẩu:** màn khoá PIN/Face ID dùng trang sáng + keypad mới; OOBE PIN, Settings tạo/đổi/xác nhận PIN, app-gate PIN dùng chung; logic SHA-256 giữ nguyên.
- **Phone app:** `S_PHONE` + `screens_phone.c` theo mẫu ảnh (3×4 pill, hàng dialpad/gọi xanh/backspace, nav Calls↔Contacts, nhập `*#`, tab Contacts placeholder); mở từ tile Phone; gọi báo “Chưa hỗ trợ gọi điện”.
- **Kiểm chứng:** preview `shell-phone(.png)`, `shell-phone-dial`, `shell-lock-pin`, `shell-faceid-pin`, `shell-faceid-gate-pin`, `shell-oobe-pin`; `PHONE_HOST_TEST_PASS fails=0`, `FACEID_HOST_TEST_PASS fails=0`.
- **Build/flash:** shell sha `2e08b449…`, initramfs `29.103.368 B` sha `cd6efc71…`; boot `48.672.768 B` sha `48d51144…`, recovery `24.584.192 B` sha `57fa1a6c…`; flash recovery `VERIFIED`, boot `violet-linux`. Máy đang có NovaBrowser Gecko harness foreground giữ DRM nên chưa chụp trực tiếp màn mới trên thiết bị. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa commit/push.

## Thông báo kết nối di động (SIM/Wi-Fi/Bluetooth) trên launcher khi khởi động (2026-12-19 12:41 UTC+7)

- **UI:** thẻ thông báo nền tối “Kết nối di động” trên Home gồm 3 dòng trạng thái thật: Di động/SIM (`Modem + UIM OK · chưa có QMI`), Wi-Fi (`Đang khởi động (WLFW/BDF)` → `Đang kết nối...` → `Đã kết nối: <SSID>`), Bluetooth (`hci0 chưa bind bộ điều khiển`); chấm màu xanh/vàng/đỏ/xám; tự cập nhật ~1 s/lần; nút × đóng.
- **Kiểm chứng:** preview `out/vqg-demo/shell-home.png`; chụp frame Home thật trên thiết bị thấy thẻ cập nhật từ WLFW → Đang kết nối; shell `44476a6f…`, boot `c7f2d9ae…`, recovery `13c3e8f7…`; flash recovery `VERIFIED`, boot `violet-linux`. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa commit/push.

## VQEAF Store: địa chỉ dịch vụ cấu hình được, /health và chẩn đoán lỗi (2026-12-19 13:46 UTC+7)

- **Dịch vụ:** `catalog_server.py` thêm `GET /health` JSON ngắn
  (`{"ok":true,"version":"2.0","apps":N}`), in URL thực tế, gợi ý IP LAN +
  cấu hình `assets/store.conf` khi `--host 0.0.0.0`.
- **App VQEAFStore:** đọc `host`/`port`/`addr` từ `assets/store.conf` /
  `data/store.json` (mặc định `127.0.0.1:8099`; build `-DSTORE_NET_HOST`/
  `-DSTORE_NET_PORT` qua `VQEAF_CFLAGS`; env host `VQEAF_STORE_ADDR`); thêm
  quyền `storage.read`; health check không chặn 2,5 s; banner + màn hình
  Dịch vụ cửa hàng (chạm avatar) hiển thị địa chỉ, mã lỗi
  `refused`/`timeout`/`bad-response`/`config`, gợi ý sửa, nút **Thử lại**;
  đổi cấu hình đóng socket cũ và mở lại; giữ catalog nhúng khi lỗi.
- **Gói preload:** `rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp`
  cập nhật sha256 `caa43904…` (`1.037.570` B); docs/novalinux.md, docs/qeaf.md
  ghi hướng dẫn PC `--host 0.0.0.0`, firewall, `data/store.json`.
- **Kiểm chứng:** 52 test VQEAFStore OK, `test_vqe_packages` 26/26 OK,
  `qeaf validate` arm64 + x86_64 OK, snapshot host banner/màn hình dịch vụ;
  chi tiết ở `CHANGELOG/2026-12-19.md`. Chưa build rootfs/boot/flash, chưa
  commit/push.

## Bàn phím: nhập bằng giọng nói, chữ/số lớn hơn, icon font DEL/GO/SHIFT (2026-12-19 14:56 UTC+7)

- **Giọng nói:** helper `/usr/bin/nova-kb-voice` (musl static 46.304 B) nối driver mic qua `nova-audio-route mic` → `arecord` 16 kHz mono → `whisper-cli` tiếng Việt (`/opt/model/ggml-base-q5_1.bin`, fallback tiny), client `nova-kb-voice.h`; nút mic trên toolbar hoạt động ở IoT, Files, Browser C, Nova AI, QEAF IME và shell VQE (đổi tên thư mục/Wi-Fi trường chữ; chặn mật khẩu/PIN và ô cổng số IoT); hiển thị trạng thái nghe/nhận dạng/lỗi.
- **Giao diện:** `nova-kb.c` dùng chữ Roboto lớn hơn (4×/5×, phụ 2×) và Material Icons cho DEL (`U+E14A`), GO (`U+E5CA`), SHIFT (`U+E5D8`), emoji, globe; shell VQE phóng to nhãn phím + thêm pill **Giọng nói** cạnh **Clipboard**.
- **Đóng gói:** `org.novalinux.keyboard` 0.1.0 thêm `nova-kb-voice.h`; `make_rootfs.sh` build helper musl static; preview `out/iot-preview/iot_*_kb.png`, `out/vqg-demo/shell-wifi*-kb.png`.
- **Kiểm chứng:** stub test `VOICE_CLIENT_TEST_PASS`; rootfs build rc=0 (`initramfs.cpio.lzma` `29.171.296 B` sha `08d0f392…`), boot image `48.738.304 B` sha `5edd02a4…` (chưa flash); `test_vqe_packages` 26/26 OK; syntax/preview các app OK. Chi tiết ở `CHANGELOG/2026-12-19.md`; chưa commit/push.

## NovaBrowser chế độ điện thoại dùng bàn phím & thành phần OS (2026-12-19 17:07 UTC+7)

- **Kiến trúc:** bỏ `matchbox-keyboard`/`keyboard.xml` và cử chỉ/OSK tự viết. `nova-phone` vẽ thanh trạng thái (`nova-status.c`), dải Home + pill (`nova-home-indicator.c`), bàn phím OS (`nova-kb.c`: 4 hàng, Telex, trang 123, toolbar 7 icon) + clipboard OS (`nova-clipboard.c`) + theme/font OS (Roboto/MaterialIcons); hiện/ẩn bàn phím theo `_MB_IM_INVOKER_COMMAND` từ focus ô nhập của Firefox, ép hình học Firefox 1080×2196 ↔ 1080×1404 (trang reflow `ih=971` ↔ `ih=601`); gõ bằng XTest (pool keycode, Shift cho chữ hoa).
- **Cảm ứng:** `nova-touch` dùng `nova-gesture.c` (Home/Recents/Control/Back/prev/next theo vùng + ngưỡng OS, ghi `/opt/state/after_app` rồi `run.stop`) và `nova-scroll.c` (slop/khoá trục/quán tính → bánh xe XTest); chạm trang = click, chạm vùng UI = chuột.
- **Kiểm chứng:** trên máy thật — launch → tiêu đề trang 5–7 s; invoker op=1/2 đổi bàn phím & co giãn Firefox; gõ Telex `việt Á`, trang số, backspace, dán mục clipboard OS thật (`total=10`); cuộn `notches=4 vy=2589px/s` + fling `scroll=395→658→1053`; cử chỉ Back (`Alt+Left`), Home (`after_app=home`, shell `home handoff`), Recents, Control, prev đều chạy. Chi tiết `docs/gecko-phase0-report.md` §10, `docs/gecko-decisions.md` mục 5, `CHANGELOG/2026-12-19.md`; chưa flash, chưa commit/push.

## Firefox UI port firefox-ios/Fenix sang Rust (2026-12-19 21:12 UTC+7)

- **Loại:** lớn (UI mới + đổi tên app + Marionette)
- **Người thực hiện:** OpenCode agent (SubQ Savant)
- **Phạm vi:** `tools/firefox-rs/{Cargo.toml,src/lib.rs,native/main.c,native/ffx.c,assets/*,build.sh}` (thư mục mới); `tools/display-bridge/phone/{user.js,userChrome.css,deploy.sh}`; `tools/display-bridge/xorg/harness.sh`; thiết bị `/opt/apps/novabrowser/{app.conf,assets/icon.rgba}`; docs `docs/gecko-phase0-report.md` §11, `docs/gecko-decisions.md` mục 6.
- **Tóm tắt:**
  - **Rust `firefox-ui`** (staticlib `firefox_ui`, release z/LTO/abort/strip; main C + cầu X11/XTest `ffx.c`) = một tiến trình X11 6 cửa sổ override-redirect (status, home-indicator, ui, topbar, bottombar, keyboard) vẽ 5+1 màn kiểu Fenix tiếng Việt theme tối: Home (logo Firefox, 7 lối tắt + «Thêm lối tắt», pill chặn theo dõi, ô địa chỉ, toolbar), Browser (top bar hamburger/pill/«Đăng nhập» xanh; bottom bar chia sẻ + pill địa chỉ + reload, back/fwd/+ /…/badge thẻ), menu bottom sheet (nền ảnh trang chụp trước khi UI che, thẻ mặc định, 4 lối tắt, Đăng nhập, Cài đặt), Cài đặt («Xong» trả về Browser/Home), Thẻ (thẻ viền gradient + preview 300×504, segmented, thùng rác/+/check), Danh sách Dấu trang/Lịch sử (native, 14 dòng × 136 px, tap mở URL, back về màn trước).
  - **Điều khiển Gecko:** Marionette cổng 2828 (`--marionette -remote-allow-system-access`, `WebDriver:NewSession` + `Marionette:SetContext chrome`) — navigate/new_tab/close_tab/select_tab/go_back/go_forward/reload/JS_STATE và `WebDriver:ExecuteAsyncScript` truy vấn Places (`PlacesUtils.promiseDBConnection`); ẩn toàn bộ chrome desktop bằng `userChrome.css` (`height:100vh`), `user.js` thêm `marionette.port=2828` và bỏ `remote.active-protocols=0`; `harness.sh` phone chạy `firefox-ui` + `MARIONETTE`, log `ff.err`; `deploy.sh` đẩy profile CSS/JS + build Rust.
  - **Thành phần OS giữ nguyên:** bàn phím/Telex/clipboard/mic (`nova-kb.c`, `nova-clipboard.c`, `nova-kb-voice.h`), thanh trạng thái (`nova-status.c`), dải Home (`nova-home-indicator.c`), theme/font OS; tiêm chữ trang bằng XTest (`inject_diff`, `ffx_focus_firefox()`); `nova-touch`/`nova-gesture`/`nova-scroll` không đổi.
  - **Đổi tên:** `/opt/apps/novabrowser/app.conf` `NAME=Firefox ICON=F` + `assets/icon.rgba` mới; shell đang chạy giữ danh sách cũ tới lần khởi động kế tiếp (không giết `nova-shell`).
- **Kiểm thử / bằng chứng (máy thật xorg-shadow, `tools/vtouch.c` event6 + `nova-touch` thứ hai, xwd/probe/ascii):**
  - Launch qua shell (`LAUNCHED at 1797688351 tile=667,1322`) → `firefox: start 1080x2340 status=72 bottom=72 vi=1` → `marionette connected`; Firefox `(0,228) 1080×1812` ↔ `1080×1248` khi bàn phím (invoker op=1/2).
  - Browser: probe `#1e6be0` (nút Đăng nhập), `#2a2930` (pill), trang trắng; back/forward đổi tiêu đề Wikipedia; `reload ok=true`; sao chép địa chỉ → clipboard.d `14 1 https://vi.wikipedia.org/wiki/Vi%E1%BB%87t_Nam`; «+» new tab → Home; Thẻ preview `preview=true`, card → Browser, thùng rác `close tab sel=1 n=2` / `sel=0 n=1 multi=false` → Home; check → Browser.
  - Menu từ Browser `page_preview=true`; Settings từ Browser/Home: `settings done -> Browser/Home`; X và chạm nền đóng menu; toast đăng nhập/mặc định/tính năng.
  - Lối tắt: Tải xuống → «Downloads — Mozilla Firefox»; Mật khẩu → «Passwords — Mozilla Firefox» (invoker op=1); Dấu trang `open list kind=0 raw_len=318 items=4`, tap dòng 0 → «Learn about Mozilla»; Lịch sử `kind=1 raw_len=3117 items=24`; back → Browser.
  - Ô địa chỉ Browser prefill + Enter commit/navigate/kbd hide; «Thêm lối tắt» `edit from=Home`; clipboard `tool clipboard total=11`, `clip paste idx=0` URL đã chép; VI → toast «Telex: tiếng Việt tắt», `kb_vi=0`; Home back/fwd toast.
- **Lưu ý / việc còn lại:** Đăng nhập/Đồng bộ/mặc định và segmented Riêng tư/Đồng bộ chỉ toast; danh sách 14/24 mục, chưa cuộn/long-press; touch=false (click XTest); mic cần helper chroot; đã dọn file tạm, trả `kb_vi=0`/`mode=phone`/`variant=xorg-shadow`/`url` Wikipedia VI; chưa flash, chưa commit/push. Chi tiết `docs/gecko-phase0-report.md` §11, `docs/gecko-decisions.md` mục 6, `CHANGELOG/2026-12-19.md`.


## Firefox: đổi package thành `org.mozilla.firefox` (2026-12-20 07:25 UTC+7)

- **Loại:** nhỏ (đổi định danh app + state lưới trên thiết bị)
- **Người thực hiện:** phiên agent WorkBuddy
- **Phạm vi:** thiết bị `/opt/apps/org.mozilla.firefox` (đổi tên từ `novabrowser`), `/opt/state/{home_layout,home_order,files_recent}`; repo `README.md`, `build/make_rootfs.sh`, `tools/display-bridge/xorg/{harness.sh,launch_via_shell.sh}`; docs `docs/gecko-phase0-report.md` §12, `docs/gecko-decisions.md` mục 7.
- **Tóm tắt:** id/package app = tên thư mục dưới `/opt/apps` → `mv /opt/apps/novabrowser /opt/apps/org.mozilla.firefox` (giữ `app.conf` `NAME=Firefox EXEC=run.sh ICON=F VERSION=0.0.1`, `run.sh` trỏ `/opt/state/novabrowser-gecko/harness.sh`, `assets/icon.rgba`). Thay `novabrowser` bằng `org.mozilla.firefox` trong `/opt/state/home_layout` (ô trang 1 hàng 0 cột 2), `home_order` (dòng 15), `files_recent`. Dừng mềm app (`run.stop`), handoff về shell gọi `shell_scan_apps()` (không giết `nova-shell`), chạm `home_layout` để dựng lại mô hình lưới.
- **Kiểm chứng:** dump debug `state` → `apps=20`, `14 org.mozilla.firefox Firefox run.sh`; mở lại qua tile (`launch_via_shell.sh 667 1322`, `LAUNCHED at 1797726242`) → `XORG_OK pid=27847`, `FIREFOX_START pid=27865`, `WIN … "Việt Nam – Wikipedia tiếng Việt — Mozilla Firefox"`. Chưa flash, chưa commit/push.

## Firefox chạy trên Nova Native Userspace (không Alpine): harness Rust tĩnh `nova-firefox` (2026-12-20 09:05 UTC+7)

- **Loại:** lớn (tương thích OS mới — thay harness shell bằng ELF tĩnh)
- **Người thực hiện:** phiên agent WorkBuddy
- **Phạm vi:** `tools/firefox-harness-rs/` (crate mới: `Cargo.toml`, `.cargo/config.toml`, `src/{main.rs,core.rs,lib.rs}`, `build.sh`, `deploy.sh`); docs `docs/gecko-phase0-report.md` §13, `docs/gecko-decisions.md` mục 8.
- **Tóm tắt:** OS Nova Native Userspace không có `/bin/sh`/BusyBox/mount/chroot trên host → `run.sh` (`#!/bin/sh`) và `harness.sh` không chạy được. Viết lại launcher thành ELF tĩnh `aarch64-unknown-linux-musl` `nova-firefox` (489.632 B, linker `rust-lld`, không interpreter): mount(2)/umount2/chroot(2)/mkdir/symlink/chmod/mkfifo, sinh `xorg.conf` (trùng byte với `write_xorg_conf`), Xorg/Xvfb/weston + `xrandr`, spawn `nova-touch`/`firefox-ui`/`firefox-esr` trong `/opt/geckoroot`, watcher xdotool, helper Phase 0, cleanup; log tương thích harness.sh; phone khởi động `about:blank`. `deploy.sh` đặt `$BASE/nova-firefox` + `app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox`.
- **Kiểm chứng:** `cargo test --lib` 7/7 pass; `xorg.conf` diff 0 dòng với shell; ELF aarch64 tĩnh, không chuỗi `alpine`/`/bin/sh`. **Đã cài lên userdata** qua SSH recovery (mount `/dev/mmcblk0p87` tại `/mnt/u`): `$BASE/nova-firefox` sha256 `00bf5dd4…`, `app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox`; `firefox-ui` build lại trong chroot recovery (2.356.328 B), sync + umount sạch. Chưa test chạy trên ảnh native; chưa flash, chưa commit/push.

## Build boot image Nova Native trên host Windows (không WSL) + trạng thái nạp qua recovery (2026-12-20 11:18 UTC+7)

- **Loại:** vận hành build/flash (không đổi mã nguồn)
- **Người thực hiện:** phiên agent WorkBuddy (phiên OpenCode song song vẫn tự build/flash các bản mới hơn)
- **Phạm vi:** `tmp/native_build_win.py` (script tạm ngoài repo), `tools/firefox-harness-rs/deploy.sh` (tự nhận recovery), `tmp/{wait_recovery.py,do_flash.py}`.
- **Tóm tắt:** `wsl.exe` bị chặn và Git Bash thiếu `cpio`/`xz` → `tmp/native_build_win.py` nhân bản đúng 3 script chuẩn (`build_native_userspace.sh` copy binary + `BUILD_MANIFEST.txt`; `build_native_initramfs.sh` với `NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1` → staging, kiểm ELF aarch64 tĩnh, không `.apk`/chuỗi `alpine` trong file text, manifest, cpio newc + LZMA alone `-9`; `build_native_boot.sh` → `tools/mkbootimg.py` + verify header v2, cmdline, ramdisk trùng khít → `boot_verify=OK`), đọc kernel/dtb/template/legacy rootfs qua UNC WSL. Build 09:52 (initramfs 4.145.987 B, boot 23.715.840 B sha `935017c3…`) sau đó bị các bản của phiên OpenCode thay thế (10:25 `7e4f8cd6…`, 11:01 `88542505…`, 11:10 `5a061c91…`, 11:15 `b63ff271…`). Nạp qua recovery từ phiên này **chưa thực hiện được**: recovery SSH chỉ với tới một lần (`violet-recovery`, `/usr/bin/flash-image`, `rndis0` 192.168.42.1/24, `wget --spider` HTTP_OK) nhưng adapter host RNDIS "Ethernet 4" lúc APIPA 169.254.x, lúc link 0 bps/media disconnected, không có quyền admin đặt IP tĩnh → `tmp/do_flash.py` hết giờ sau 10 phút (`RECOVERY_NOT_REACHED`); **không có lệnh `flash-image` nào chạy từ phiên này, không ghi gì vào p76/p77**.
- **Kiểm chứng:** ảnh hiện tại `out/boot-nova-native-full.img` 23.756.800 B sha `b63ff271…` (hver 2, page 4096, kernel 18.930.433, ramdisk 4.190.051 = file initramfs trong `out/native/`); serial COM8 `cat /usr/share/nova/initramfs-manifest.txt` → `date=2026-12-20T04:10:29Z git=2c52f3d alpine_packages=none` (khớp bản 11:10 đã flash + verify read-back theo CHANGELOG 11:13); `hw`: pin 2% (4,426 V, Not charging), charger 1.
- **Lưu ý / việc còn lại:** RNDIS/DHCP phía host vẫn chập chờn (chưa có kênh SSH để kiểm chứng runtime Firefox D/C/A trên OS native); chưa commit.

## Firefox: khay Thẻ dạng lưới nhiều thẻ theo ảnh thiết kế (2026-12-20 21:05 UTC+7)


- **Loại:** giao diện (Firefox UI Rust) + primitive chữ của OS
- **Người thực hiện:** phiên agent WorkBuddy
- **Phạm vi:** `tools/firefox-rs/src/lib.rs`, `tools/display-bridge/phone/nova_ui_x11.c/.h`, `tmp/uiprev/` (bộ dựng ảnh xem trước trên host, ngoài repo), docs/changelog.
- **Tóm tắt:**
  - **Khay Thẻ:** đổi từ 1 thẻ lớn sang lưới 2 cột × 3 hàng (thẻ 473×504 bo 28 @ x=46/561, y=168+596·hàng, 6 thẻ/trang chứa thẻ đang chọn). Thẻ thường viền mảnh `#413e48` 3 px; thẻ đang chọn viền gradient conic dày 9 px nới ngoài (bán kính 38, 23 mốc màu trong `rrect_ring_conic` đo từ ảnh: tím oải hương → hồng đào → cam san hô → tím sẫm). Ảnh xem trước: tab Trang chủ vẽ trang chủ thu nhỏ (`draw_mini_home` viết lại: thẻ cập nhật gradient dọc `vgrad_rrect` `#3c3b41`→`#56545c` 176 px bo 24, nút × 44 px, 3 dòng chữ 24 px, nút tím «Tìm hiểu thêm», lưới 4×2 lối tắt 70×70 r18, tên 24 px trắng/xám); tab web dùng ảnh chụp 300×504 fit giữa hoặc khung giữ chỗ. Dưới mỗi thẻ: logo Firefox 47 px + tên đậm 49 px giãn chữ 3 px («Trang chủ»…), canh giữa. Thanh phân đoạn «Riêng tư | Thẻ | Đồng bộ hóa» y 1968..2083 (track `#1a1822`, pill «Thẻ» 124×92 `#121214`, chữ đậm 50 px). 3 nút tròn r=62 tâm y 2208: thùng rác (131, glyph nét mảnh tự vẽ `draw_trash_glyph`), «+» (539, icon 64), tích tím `#b194ff` (948, glyph tích nét tròn dày tự vẽ `draw_check_glyph` + `thick_seg`).
  - **Chạm (`tap_tabs`):** vùng thẻ x±8, y-8..y+H+86 (gồm cả nhãn); thanh phân đoạn chỉ pill «Thẻ» (470..610) không làm gì, còn lại toast «Chỉ hỗ trợ thẻ thường»; 3 nút tròn ±70 (thùng rác đóng thẻ hiện tại → về Home nếu là thẻ cuối, «+» thẻ mới, tích chọn lại thẻ hiện tại).
  - **Chữ OS:** thêm `nv_text_px`/`nv_textw_px` + bản `_sp` (giãn chữ) vào `nova_ui_x11.c/.h` — cỡ pixel tường minh, không đi qua `font_scale` và không ghi `/opt/state/font_scale`; `nv_text`/`nv_textw` gọi lại bản px; `TTF_GLYPHS` 768→1024. Rust thêm `text_px/text_px_c/text_px_bold_sp/text_px_bold_c_sp/trunc_px` (`BOLD_SP=3`), bỏ icon `I_TRASH`/`I_CHECK` khỏi khay Thẻ.
  - **Xem trước trên host:** `tmp/uiprev/` dựng `lib.rs` + `nova_ui_x11.c` thật bằng MinGW gcc + rustc (font Roboto/MaterialIcons stage sẵn) → `prev.exe` xuất `tabs0..3.png` 1080×2340 (2 thẻ Trang chủ, Trang chủ + web, 5 thẻ, 6 thẻ) và chế độ `9` đo bề rộng chữ.
- **Kiểm thử / bằng chứng:**
  - Đối chiếu số đo với ảnh tham chiếu 1080×2340 (PIL, model không nhận ảnh): logo Firefox 677..718 × 701..743 (ảnh 675..717 × 701..743); chữ «Trang chủ» 729..915 × 703..743 (ảnh 729..914 × 703..743, chữ T cao 30 px); thanh phân đoạn «Riêng tư» 259..361 / «Thẻ» 505..572 / «Đồng bộ hóa» 664..904 (ảnh 260..362 / 504..577 / 665..907), đỉnh chữ 2009 (ảnh 2010); thùng rác 109..153 × 2183..2233 trùng khít ảnh; «+» 522..559 × 2191..2228 (ảnh 523..559 × 2191..2228); × 458..481 × 204..227 (ảnh 458..482 × 204..227); nhãn «Tìm hiểu thêm» 209..359 × 289..311 (ảnh 208..356 × 289..310); tích 930..970 × 2197..2220 (ảnh 929..970 × 2196..2220). Khác biệt còn lại chủ yếu do chữ đậm giả lập (Roboto thường vẽ đôi +2 px + giãn 3 px) và câu chữ 3 dòng thông báo trong ảnh bị mờ nên phải phỏng đoán.
  - Lưới 6 thẻ: hàng 3 ở y 1351..1872, nhãn 1890..1935, thanh phân đoạn 1968..2082 → không đè nhau.
  - `cargo build --release --target aarch64-unknown-linux-musl --manifest-path tools/firefox-rs/Cargo.toml`: thành công (còn cảnh báo cũ `c_ulong`, `text_bold_r`, `ffx_width/height/shortcut`).
- **Lưu ý / việc còn lại:** thiết bị vẫn không phản hồi RNDIS/SSH (`ping 192.168.42.1` timeout) → **chưa deploy `nova_ui_x11.{c,h}` vào `$BASE/os`, chưa build lại `firefox-ui` và chưa kiểm chứng trên máy thật**. Chưa commit/push.
## Wi-Fi có IP nhưng không duyệt web: tuyến mặc định rtnetlink, SNTP, wifi-join mạng đã lưu (2026-12-21 10:52 UTC+7)

- **Loại:** native Rust userspace (`nova-network`) — sửa lỗi kernel/rtnetlink + SNTP + luồng Wi-Fi UI.
- **Người thực hiện:** phiên agent WorkBuddy.
- **Phạm vi:** `native/crates/nova-network/src/lib.rs`, `src/wpa.rs`,
  `src/sntp.rs` (mới), `src/bin/nova-wifid.rs`, `src/bin/wifi-join.rs`,
  `docs/NOVA_NATIVE_ARCHITECTURE.md` §7.
- **Nguyên nhân (3 lỗi độc lập):**
  1. **Thiếu tuyến mặc định:** `build_default_route_msg()` thiếu 4 byte
     `rtm_flags` của `struct rtmsg` → thuộc tính `RTA_GATEWAY`/`RTA_OIF` lệch
     3 byte, kernel trả `EINVAL`; caller `let _ = set_default_route(...)` bỏ
     qua lỗi. `/proc/net/route` chỉ có tuyến link `192.168.0.0/24`, mọi gói
     ra ngoài không có cửa. Đã thêm `rtm_flags = 0` (4 byte); unit test
     `route_message_layout` kiểm thêm vị trí thuộc tính; `nova-wifid`/
     `wifi-join` log lỗi thay vì bỏ qua.
  2. **`wifi-join <ssid đã lưu> -` làm rớt mạng đang chạy:** UI gọi
     `wifi-join` với `-` cho mạng đã lưu; code cũ `ADD_NETWORK` mới với
     `key_mgmt=NONE` (không nối được AP có mật khẩu), `SELECT_NETWORK` của
     wpa_supplicant đánh `disabled=1` mọi mạng khác, thất bại thì
     `REMOVE_NETWORK` + `SAVE_CONFIG` ghi cả hai mạng `disabled=1` vào
     `/opt/wifi/wpa_supplicant.conf` → `wpa_state=INACTIVE`, mất kết nối.
     Thêm `WpaCtrl::list_networks/find_network` + `parse_list_networks`;
     `wifi-join` dùng lại `id` mạng đã lưu (cập nhật `psk` nếu có mật khẩu
     mới), khi thất bại `SELECT_NETWORK` lại mạng đang dùng trước đó.
  3. **Đồng hồ 1970 → HTTPS "certificate is not yet valid":** máy không có
     pin RTC, `/init` chỉ khôi phục `/opt/state/time`; script `time-sync`
     (busybox ntpd) của ảnh Alpine không còn. Thêm `sntp.rs` (SNTP UDP/123
     `pool.ntp.org` → `time.google.com` → `time.cloudflare.com`, phân giải
     qua resolver hệ thống, `clock_settime(CLOCK_REALTIME)`, ghi
     `/opt/state/time` dạng `YYYY-MM-DD HH:MM:SS`, tôn trọng
     `/opt/state/time_auto=0`). `nova-wifid` gọi sau DHCP + lặp mỗi 6 giờ;
     `wifi-join` gọi sau DHCP.
- **Kiểm chứng trên máy thật (ảnh `51f03f36…` đang chạy, SSH 192.168.42.1):**
  - Trước sửa: `wpa_state=INACTIVE`, `operstate=down`, hai mạng `[DISABLED]`,
    `/opt/state/airplane=1`, không có tuyến `0.0.0.0/0`, `nslookup`/`wget`
    timeout; TLS từ python trong chroot: `CERTIFICATE_VERIFY_FAILED:
    certificate is not yet valid` (clock 1970-01-06).
  - Hot-fix nhị phân mới vào `/usr/bin` (md5 khớp bản build): `wifi-join
    TOTOLINK_A720R -` → tái dùng mạng id 1, `WIFI-OK`, `time 2026-12-21
    03:37:54 UTC via pool.ntp.org (115.165.161.155:123)`, DHCP
    192.168.0.7/24 gw 192.168.0.1; `/proc/net/route` có
    `wlan0 00000000 0100A8C0 0003`; `ping 192.168.0.1` 0% loss;
    `nslookup example.com` OK; `wget http://example.com` 577 B OK; TLS
    python trong chroot: TLSv1.3 + `HTTP/1.1 200 OK` tới example.com.
    Đặt `/opt/state/airplane=0`.
  - Firefox (tiến trình đang chạy, qua kênh `dbg.cmd`): `open
    https://example.com` → cửa sổ "Example Domain — Mozilla Firefox";
    `open https://www.youtube.com` → "YouTube — Mozilla Firefox".
  - Dọn `/tmp/setroute`, `/tmp/wifi-join`, `/tmp/nova-wifid`; dừng HTTP
    server tạm trên host.
- **Ảnh đã đóng gói (chưa flash):** delta-repack từ initramfs mới nhất của
  phiên ZCode (`tmp/repack_initramfs.py`, cpio newc + LZMA alone, cập nhật
  `usr/share/nova/initramfs-manifest.txt`):
  - `out/native/initramfs-nova-native-wififix.cpio.lzma` 6.748.668 B sha256
    `e0588383cd28b70481a6c08a00ef77735c0cf7d45359ddfde22de228262a2dc5`
  - `out/boot-nova-native-wififix.img` 26.316.800 B sha256
    `a36411d46411383c2da9de97c753f2fcf5330e35a70e211ff0ae9db1783c92d7`
    (`boot_verify=OK`, ramdisk nhúng trùng khít, `nova-wifid` 456.000 B sha
    `66549ee6…`, `wifi-join` 417.024 B sha `ed1c53cf…`).
- **Lưu ý / việc còn lại:** máy đang pin **2%** (Charging) và ảnh
  `out/boot-nova-native-full-latest.img` của phiên ZCode (03:11 UTC) **chưa
  có** bản sửa này — flash `latest` sẽ tái hiện lỗi sau reboot; cần flash
  `boot-nova-native-wififix.img` qua recovery (hoặc build lại full từ working
  tree) khi pin đủ và có xác nhận người dùng. Binaries trong `/usr/bin` hiện
  là bản hot-swap (mất khi reboot). Chưa chạy host `cargo test` (không có
  Linux runner); logic thuần đã kiểm qua compile aarch64 + chạy thật trên
  máy. Chưa commit/push.
