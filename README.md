# NovaLinux (violet)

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
- **QEAF runtime** (`tools/qeaf`): chạy app `.qeapp` / `.vqea` / `.vqea-run`,
  kể cả hộp **VQEAF Container Format v1.0** (header 64 B + manifest + payload +
  trailer, chữ ký Ed25519 trên `archive_sha256`, delta patch, asset theo
  profile) — xem [docs/qeaf.md](docs/qeaf.md) §11 và
  [docs/VQEAF_CONTAINER_FORMAT.md](docs/VQEAF_CONTAINER_FORMAT.md). Tệp không có
  magic `VQFA` vẫn đi đường ZIP cũ y nguyên.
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

## Trạng thái phần cứng (đo trên máy 2026-12-21)

Chi tiết từng mục và bằng chứng: [docs/COMPATIBILITY_MATRIX.md](docs/COMPATIBILITY_MATRIX.md).

| Nhóm tính năng | Trạng thái thực đo |
|---|---|
| Màn hình, cảm ứng, phím nguồn/âm lượng, tần số CPU | **OK** |
| Wi-Fi | **OK** - `wlan0` WPA2, DHCP `192.168.0.7`, NTP; SSH qua Wi-Fi hoạt động |
| Đèn pin, rung | **OK** (console `torch`/`vibrate`) |
| Bộ nhớ / userdata `/opt` | **OK** - đọc GPT bằng Rust, mount ext4 |
| Âm thanh | **PARTIAL** - PCM + mixer ALSA Rust chạy; route/UI còn thiếu |
| Bluetooth | **PARTIAL** - `hci0` có nhưng MGMT không có controller (WCN3990) |
| GPU (Adreno 612) | **BLOCKED** - kernel chỉ có KGSL, Mesa cần `drm/msm`; CPU renderer là fallback |
| Cảm biến, xoay tự động | **BLOCKED** - SSC chưa deploy (IIO chỉ VADC) |
| Camera, GPS, tai nghe, cuộc gọi/SMS/data, vân tay, ngủ sâu | **MISSING** - cần daemon userspace |
| Đài FM | **MISSING** - kernel không có node V4L2 radio |
| Sạc / mức pin | **PARTIAL** - sạc chạy, gauge báo sai ~2% |

Ghi chú: lỗi tự khởi động lại sau ~1 phút chưa tái diễn khi kiểm tra
(`uptime` 522 s), nghi liên quan bất ổn USB/sạc hơn là lỗi init.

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
