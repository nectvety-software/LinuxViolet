# NovaLinux (violet)

**[Tiếng Việt](README.md) | [English](README_EN.md)**

Linux thuần cho **Xiaomi Redmi Note 7 Pro** (`violet`, Snapdragon 675 / SM6150),
không dùng Android userspace, không LVGL. UI vẽ trực tiếp qua DRM/KMS, app native
chạy trên runtime QEAF (ABI v2–v9; hiện hành v9, thêm socket TCP/UDP `net.internet`). Nhật ký thay đổi: [CHANGELOG.md](CHANGELOG.md).

## Thành phần

- **Launcher** (`tools/launcher`): Home 2 space (dashboard/apps), Control Center,
  bàn phím ảo (Telex tiếng Việt), Settings, Files, Music + Player, Recents,
  kéo-thả dock, clipboard hệ thống nhiều mục dùng chung.
- **VQE shell** (`tools/shell`): giao diện chính chạy trên VQE (Home, Apps,
  Control Center, Recents, Settings tiếng Việt); điều khiển Wi-Fi/BT, đèn pin,
  xoay, âm lượng, chế độ CPU, rung, ngủ sâu, nguồn; một bàn phím OS dùng chung
  có nút Clipboard và picker lịch sử cho Wi-Fi/đổi tên thư mục.
- **nova-hw** (`tools/hw`): CLI điều khiển/chẩn đoán phần cứng native
  (`status`, `torch`, `vibrate`, `battery`, `thermal`, `cpu`, `gpu`,
  `storage`, `usb`, `sleep`, `display`).
- **UI kit** (`tools/ui-kit`): framebuffer DRM/KMS, evdev, nhận diện cử chỉ,
  kéo-thả, capture region cho slider.
- **QEAF runtime** (`tools/qeaf`): cài và chạy gói app **`.vqg`** (ZIP có ký:
  `manifest.json`, module `.qen`, `assets/icon.rgba`, `SIGNATURE` HMAC-SHA256,
  tuỳ chọn `PUBLISHER.SIG` Ed25519); các định dạng cũ `.qeapp` / `.vqea` /
  `.vqea-run` bị từ chối `ERROR FORMAT_UNSUPPORTED`. Chi tiết
  [docs/qeaf.md](docs/qeaf.md), [docs/VQG_FORMAT.md](docs/VQG_FORMAT.md).
- **Driver/firmware** (`tools/drives-rs`): 19 crate Rust `no_std` vendor từ
  `REDMI-NOTE-7-PRO/drives` + bridge `drv-os`; CLI `nova-drives` (HAL 27
  feature, parser firmware ELF/MDT/BDF, codec NMEA/SMS/IR/QMI, model pin/
  charger/xoay/cpufreq/storage), C ABI `libnova_drives.a` và
  `qeaf_drives_api()` cho language runtime/dịch vụ phân tán; tài liệu
  `docs/drives.md`.
- **Trình duyệt Firefox** (`/opt/apps/org.mozilla.firefox`, package `org.mozilla.firefox`): Firefox ESR/Gecko
  (mức fork L1) qua display bridge Xorg modesetting + uinput/XTest; xem
  `docs/gecko-phase0-report.md`. Trên Nova Native Userspace (không Alpine) launcher là
  ELF tĩnh Rust `nova-firefox` (`tools/firefox-harness-rs`: mount/chroot(2)/Xorg/UI chạy
  trong `/opt/geckoroot`, `app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox`).
- **Trình duyệt C dự phòng** (`tools/browser`): engine WML/HTML port từ Qeafbrowser
  v1.7 + QuickJS (không Chromium), tải trang bằng `wget`; binary `nova-browser-c`.
- **Media** (`tools/media`, `tools/media-rs`, `tools/music`, `tools/gallery`):
  thư viện OS native phát MP3/WAV và video qua FFmpeg 9 dlopen trong `/opt/ffmpeg/lib`,
  player Rust `nova-music-player`,
  app `nova-music` (thư viện + now-playing), `nova-gallery` (kiểu Google Photos),
  daemon phiên `nova-media`.
- **MTP responder** (`tools/mtp`): truyền file qua USB (FunctionFS).
- **Bluetooth** (`tools/bt`): `btattach`, HAL HCI thô, chẩn đoán WCN3990.
- **Recovery** (`rootfs-overlay-recovery`): flash boot/recovery với xác minh
  SHA-256 và đọc lại.

## Trạng thái phần cứng (đo trên máy 2027-01-01 08:40 UTC+7; cập nhật 17:15 UTC+7)

Chi tiết từng mục và bằng chứng:
[docs/COMPATIBILITY_MATRIX.md](docs/COMPATIBILITY_MATRIX.md),
[docs/HARDWARE_COMPATIBILITY.md](docs/HARDWARE_COMPATIBILITY.md) (mục cập nhật
2027-01-01) và [docs/GPU_CPU_AUDIT_2026-12-31.md](docs/GPU_CPU_AUDIT_2026-12-31.md).
Kernel `4.14.357-openela-perf-ge03e5ba22586-dirty #10` (build 31/12 13:43 UTC);
đo qua SSH RNDIS `192.168.42.1` và Wi-Fi `192.168.0.7`, `uptime` 2 phút lúc đo
(máy vừa reboot trong lúc kiểm tra).

Cập nhật 17:15 UTC+7 sau khi flash **boot `4e06d4cb4983215c…`** (`out/boot-novalinux-gles.img`,
49.000.448 B, Alpine legacy build từ `main`, `flash-image boot` `VERIFIED`):
ảnh gồm vân tay (`nova-fingerprint`/`nova-fptouch`), kho bảo mật (`nova-vault`),
Files/Gallery/Shell mới, backend GLES và probe `egl_info`/`gles_frame_test`/
`vqg_gles_test` trong `/usr/bin`; các dòng GPU / OpenGL ES–EGL / Vân tay dưới
đây đã đối chiếu lại trên ảnh mới (`violet-linux`, `nova-shell` + `nova-fptouch`
chạy, `nova-fingerprint status` `READY enrolled=0`, `nova-vault status`
`INIT n=0`). Chi tiết build/flash: `CHANGELOG/2027-01-01.md` mục 13:45, 15:40,
17:00; backup `D:\backups\violet-before-flash-gles-20270101`.

| Nhóm tính năng | Trạng thái thực đo |
|---|---|
| Màn hình, cảm ứng, phím nguồn/âm lượng | **OK** — DSI-1 `nt36672a` 1080×2340, backlight `4095/4095`; `NVTCapacitiveTouchScreen` (`event1`), `qpnp_pon` (`event0`), `gpio-keys` (`event2`) |
| Tần số CPU / cpufreq | **PARTIAL** — 8 CPU, governor `schedutil`; `policy0` (CPU0–5) `1708800 kHz`, `policy6` (CPU6–7) `2016000 kHz`; `min` bị ghim lại bằng `max` sau reboot (bản sửa 31/12 chưa bền qua reboot) |
| Wi-Fi | **OK** — `wlan0` WPA2-PSK `TOTOLINK_A720R` 2,4 GHz (CCMP), DHCP `192.168.0.7`, ping gateway `192.168.0.1` mất 0% |
| Bluetooth | **OK (controller)** — `hci0` trên `ttyHS0` (WCN3990), `02:A9:B9:2A:EF:DC`, tên `LinuxViolet-Phone`, Powered/Discoverable/Pairable, UUID Audio Source; A2DP với headset thật chưa kiểm chứng |
| GPU KGSL / Vulkan (Adreno 612) | **OK** — `/dev/kgsl-3d0` `Adreno612v1`, `/dev/dri/card0` + `renderD128`; `gpu-vk-probe` Turnip `pixel_check=PASS`, 200 submit trung bình `0,297 ms` (~3365 fps), devfreq `290–845 MHz`, governor `msm-adreno-tz` |
| OpenGL ES / EGL (Mesa Zink + Turnip KGSL) | **OK** — `freedreno` gallium cần `drm/msm` GPU (không có) nhưng **Zink** (GLES trên Vulkan) chạy qua Turnip-KGSL: EGL 1.5 + `OpenGL ES 3.2 Mesa 26.3.2`, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612)`; trên ảnh flash `4e06d4cb…`: `/usr/bin/egl_info` → `EGL_GL_OK` (FBO readback `64,128,191,255`), `VQG_BACKEND=gles /usr/bin/gles_frame_test` → `blit_rc=0 bad_samples=0`, `vqg_gles_test` (60 frame, 720×1560) `21–24 FPS` GPU so với `69 FPS` CPU. **UI vẫn mặc định CPU** vì đường GPU hiện chậm hơn (per-draw Zink + `glReadPixels`); bật bằng `VQG_BACKEND=gles` (VQE backend) hoặc build với `-DVQG_ENABLE_GLES -DNOVA_UI_GLES` |
| Đèn pin, flash, rung | **OK** — `led:torch_0|1` (`100/900`), `led:flash_0|1` (`900/1500`), `led:switch_0|1`, `vibrator`; `nova-hw torch/vibrate`, Control Center, màn hình khóa |
| Âm thanh | **PARTIAL** — card 0 `sm6150idpsndcar`, `aplay -l` có playback, `/dev/snd/*`, ADSP `ONLINE`, jack `event3/4/5` (`Headset/Button/USB_3_5 Jack`); route loa TAS2563 + ACDB cal và UI còn thiếu |
| Bộ nhớ / userdata `/opt` | **OK** — eMMC `mmcblk0p87` ext4 rw `11166 MB/109024 MB` (10%); `/` là initramfs RAM |
| Sạc / mức pin | **OK** — `100% Full`, `4381 mV`, `27,0 °C`, `health=Good`; charger `online USB_CDP` `4,78 V`; `nv_batt_capacity()` bù OCV |
| Nhiệt độ | **OK** — nhiều `thermal_zone*` đọc được; `nova-hw status` `max_temp=75,0 °C` (CPU 42–43 °C lúc đo) |
| USB gadget | **OK** — `udc.state=configured`, RNDIS + `/dev/ttyGS0`; MTP FunctionFS có mã, chưa đo truyền file trong lần này |
| Camera | **PARTIAL** — `/dev/video0..2,32,33`, `/dev/media0..1`, 27 `v4l-subdev*`; dmesg rear `imx586` (`0x586`, slave `0x34`) `Probe/ACQUIRE/START_DEV Success`; chưa có app chụp/CamX HAL trên musl, cảm biến trước (`0xd8`) chưa xác định |
| Vân tay | **PARTIAL** — QSEECOM nạp `fpctzapp` TA (`fpsensor=fpc`); `nova-fingerprint` (daemon socket `/tmp/nova-fpd.sock`, tên cũ `nova-fptouch`) enroll/verify/list/remove + DB `/opt/state/fingerprint/db.bin`, rung khi chạm; đã nối vào Cài đặt → Face ID & Mật mã, khoá màn hình, khoá ứng dụng, Kho bảo mật (`nova-vault`); **đã flash trong boot `4e06d4cb…`** (init chạy `/usr/bin/nova-fptouch 30`, log `sensor init (10,0): OK`, `daemon ready`, `nova-fingerprint status` `READY enrolled=0`); chưa `/dev/fingerprint`, chờ nghiệm thu enroll/verify bằng ngón tay thật (chưa có ngón nào đăng ký) |
| Kho bảo mật (`nova-vault`) | **OK (phần mềm)** — mã hoá ChaCha20-Poly1305 (tự viết, `selftest` PASS trên arm64 lẫn host, 3,4 s/`selftest` trên máy), `/usr/bin/nova-vault` có trong ảnh flash `4e06d4cb…`, `nova-vault status` `INIT n=0` (chưa tạo kho); UI: Cài đặt → `KHO BẢO MẬT`, Files → tab `Kho`, Gallery → `Khoá`/`Đã khoá`; chưa tạo kho/PIN/vân tay trên máy |
| Modem / cuộc gọi, SMS, data | **PARTIAL** — `subsys.modem=ONLINE`, `qmi.smdcntl8=present`; chưa có daemon QMI telephony |
| Cảm biến, xoay tự động | **BLOCKED** — IIO chỉ 2 VADC PMIC (`pm6150`, `pm6150l`), ADSP `sensor_pd` ONLINE nhưng không accel/gyro/prox/light |
| Ngủ sâu | **MISSING** — `kernel_low_power=off`, `power_states=freeze mem`, `ui_deep_sleep=0`, `suspend.success=0` |
| Đài FM | **DRIVER BUILT (chưa flash)** — WCN3990 (Cherokee) điều khiển bằng FM-HCI trên UART BT (`0x11` lệnh / `0x14` event, wake `0xFD`) mux trong `hci_qca` + V4L2 `/dev/radio0` (`qca-fm`, `CONFIG_RADIO_QCA_FM=y`), tiền nạp patch/NVM `qca-fwload` trong `init`, CLI `/usr/bin/fmctl`; build `out/boot-novalinux-fm.img` (49.045.504 B, sha256 `377b29bc…`) chờ xác nhận flash; trên boot `4e06d4cb…` đang chạy chưa có `/dev/radio0`. Đã kiểm chứng chuỗi FM-HCI bằng probe userspace (ENABLE_SLIMBUS→ENABLE_RECV→SET_RECV_CONF→TUNE 87.5 MHz, `TUNE_STATUS freq=87500 rssi=-115 serv=0`) và `qca-fwload` trên máy (patch 0x1→0x2 + NVM 20 đoạn, `btattach` OK); audio SLIMbus chưa nối, chưa có đài do thiếu tai nghe/anten |
| GPS | **MISSING** — không có `/dev/gnss*` / daemon GNSS |

Ghi chú: máy tự reboot trong lúc đo; bản sửa `cpufreq` ngày 31/12 chưa giữ
`min < max` qua reboot (xem `docs/GPU_CPU_AUDIT_2026-12-31.md`), cần đưa vào
init/boot để bền vững.

Ghi chú 17:15 UTC+7: điện thoại chạy ổn định trên boot `4e06d4cb…`
(`/bin/sh /init`, `nova-shell` + `nova-fptouch 30` chạy, `READY enrolled=0`,
`nova-vault` `INIT n=0`, pin 100%). Trước đó máy mất kết nối ~14:30–16:55
UTC+7 sau khi chạy các probe GLES/Zink (người dùng giữ nguồn để khởi động lại;
PMIC ghi `Power-off reason: KPDPWR_N (Long Power Key Hold)`); nguyên nhân chưa
xác định — theo dõi nếu tái diễn khi dùng `VQG_BACKEND=gles`.

Ghi chú 2027-01-02: đã phát triển driver Đài FM (xem `docs/fm-radio.md`):
phát hiện FM-HCI trên UART BT + chuỗi lệnh chuẩn của WCN3990, viết `qca-fm`
(`/dev/radio0`) + mux trong `hci_qca` + `qca-fwload`, build thành công
`out/boot-novalinux-fm.img` (sha256 `377b29bc…`); **chưa flash** (chờ xác
nhận), máy vẫn chạy boot `4e06d4cb…`.

## Build và nạp

Yêu cầu: WSL (aarch64-linux-gnu-gcc-12), Python 3 trên PC, điện thoại kết nối
USB (SSH `root@192.168.42.1`).

```sh
bash tools/build-ui.sh          # build UI apps cho aarch64
bash build/make_rootfs.sh       # dựng initramfs
bash build/build_boot.sh        # đóng gói boot image
```

Nạp lên máy: `tools\auto.ps1 -Flash` (build → recovery → flash → xác minh) hoặc
làm theo quy trình trong [docs/novalinux.md](docs/novalinux.md).

## Tài liệu

Xem [docs/README.md](docs/README.md): hệ thống, UI, QEAF, Wi-Fi, Bluetooth,
telephony, audio, HTTP server.
