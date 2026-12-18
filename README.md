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
- **QEAF runtime** (`tools/qeaf`): chạy app `.qeapp` / `.vqea` / `.vqea-run`.
- **Trình duyệt** (`tools/browser-rs`): `nova-browser` dùng Chromium 158
  trong `/opt/chromeroot` qua CDP, UI Rust trên `nova-ui`; có app YouTube
  riêng (`/usr/bin/nova-youtube`, tile hệ thống, bottom bar native).
- **Trình duyệt C cũ** (`tools/browser`): engine WML/HTML port từ Qeafbrowser
  v1.7 (không chạy JavaScript), tải trang bằng `wget`; giữ làm fallback.
- **Media** (`tools/media`, `tools/media-rs`, `tools/music`, `tools/gallery`):
  thư viện OS native phát MP3/WAV và video Chromium, player Rust `nova-music-player`,
  app `nova-music` (thư viện + now-playing), `nova-gallery` (kiểu Google Photos),
  daemon phiên `nova-media`.
- **MTP responder** (`tools/mtp`): truyền file qua USB (FunctionFS).
- **Bluetooth** (`tools/bt`): `btattach`, HAL HCI thô, chẩn đoán WCN3990.
- **Recovery** (`rootfs-overlay-recovery`): flash boot/recovery với xác minh
  SHA-256 và đọc lại.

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
