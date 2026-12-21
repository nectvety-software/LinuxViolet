# PROJECT AUDIT — NovaLinux (violet)

> **Trạng thái chuyển đổi (2026-12-20):** nhánh `feature/rust-native-userspace`
> đã boot **Nova Native Userspace** (Rust) trên Redmi Note 7 Pro **không có
> Alpine** - xem `NOVA_NATIVE_ARCHITECTURE.md`. Bản audit dưới đây mô tả nhánh
> legacy Alpine vẫn được giữ để rollback; **mọi phát triển mới phải theo**
> `.agents/prompts/nova-native-no-alpine.md`.

> **Cập nhật 2026-12-16:** đã kiểm toán lại phần cứng bằng kernel tree thật,
> `.config` đầy đủ, Device Tree violet và runtime qua SSH. Báo cáo mới:
> `HARDWARE_AUDIT.md` (tổng), `KERNEL_DRIVER_MATRIX.md`, `DEVICE_TREE_AUDIT.md`,
> `HARDWARE_DIAGNOSTICS.md`, `DRIVER_PORTING_GUIDE.md`,
> `FIRMWARE_SOURCE_INDEX.md`, `HARDWARE_TEST_PLAN.md`. Các thay đổi đáng chú ý
> so với bản dưới: audio tai nghe đã hoạt động (soundcard có), MTP được xác
> minh tốc độ/hash, Wi-Fi có lỗi IPA offload, BT thiếu GPIO reset (regulator
> đã có), cảm ứng là NVT, panel NT36672A Shenchao.

Ngày audit: 2026-12-10. Phạm vi: toàn bộ repository `LinuxViolet` và trạng thái
đo được trên thiết bị thật đang chạy bản build gần nhất.

Quy ước trạng thái dùng trong toàn bộ bộ tài liệu audit:

| Nhãn | Ý nghĩa |
|---|---|
| VERIFIED | Có bằng chứng đo được (log, sysfs, lệnh trên máy) trong audit này hoặc trong tài liệu kỹ thuật của repo |
| PARTIAL | Có thành phần hoạt động nhưng thiếu chức năng hoặc chỉ đúng trong điều kiện hẹp |
| IMPLEMENTED | Có mã nguồn, build được, nhưng chưa có bằng chứng chạy đúng trên phần cứng |
| MISSING | Chưa có thành phần |
| BLOCKED | Có mã nhưng bị chặn bởi driver/firmware/HAL |

Không có mục nào được đánh VERIFIED chỉ vì biên dịch thành công.

## 1. Phương pháp

1. Đọc mã nguồn, script build, overlay init, tài liệu trong `docs/`.
2. Đối chiếu với trạng thái runtime qua SSH RNDIS (`root@192.168.42.1`):
   `uname`, `/proc`, `/sys`, `ip addr`, `iw`, `bluetoothctl`, `wpa_cli`,
   `/tmp/*.log`, mount table, dung lượng, pin, thermal.
3. Build lại UI, initramfs và boot image trong WSL (không flash).
4. Chỉ ghi nhận trạng thái phần cứng khi có log/sysfs tương ứng; các mục
   không đo lại trong audit được ghi rõ là "theo tài liệu trước".

## 2. Bằng chứng runtime chính (2026-12-10)

- Kernel: `4.14.357-openela-perf-ge03e5ba22586-dirty #7 SMP PREEMPT aarch64`,
  8 CPU.
- RAM: `MemTotal 5.674.876 kB` (bản 6 GB), `MemAvailable ~5.4 GB`.
- Display: log launcher `drm: conn=28 crtc=108 mode=1080x2340x60`;
  backlight `4095`.
- USB: `rndis0` UP `192.168.42.1/24`; SSH dropbear hoạt động; ACM console bật.
- Wi-Fi: `wlan0` UP, DHCP `192.168.0.19/24`, `wpa_state` có BSSID/SSID
  (`TOTOLINK_A720R`); log `/tmp/wifi-up.log` kết thúc `== wifi-up done`.
- Pin: `capacity=14`, `status=Charging`, `voltage_now=4.423.709 µV`,
  `temp=40.6 °C`, `health=Good`.
- Lưu trữ: `/opt` = `/dev/mmcblk0p87` ext4 106.5 GB (dùng 1.8 GB);
  `/modem` = p82 vfat ro; `/btfw` = p38 vfat ro.
- Ứng dụng: `/opt/apps/org.vqeaf.productlist`, `org.vqeaf.rustv6`;
  launcher log có `Product list QEAPP v6: stop` → QEAF runtime đã chạy app thật.
- Bluetooth: `hci0` tồn tại nhưng `bluetoothctl show` trả
  `No default controller available`.
- Audio nội bộ: `/proc/asound/cards` = `--- no soundcards ---`,
  `tinymix: no card`.
- GPU: `/sys/class/kgsl/kgsl-3d0` tồn tại; không có tiến trình userspace dùng GPU.
- Camera nội bộ: các node `cam-req-mgr`, `cam_sync`, `sde_rotator`; không có
  webcam UVC cắm vào lúc audit.
- Telephony: modem đã PIL-boot (phục vụ Wi-Fi), `/dev/subsys_modem` tồn tại;
  không có voice/SMS stack.
- Sleep hệ thống: cmdline có `lpm_levels.sleep_disabled=1`; chỉ có screen
  sleep/deep-sleep ở mức launcher (xem `docs/ui.md`).

## 3. Kiểm kê thành phần và trạng thái

| # | Thành phần | Trạng thái | Bằng chứng / ghi chú |
|---|---|---|---|
| 1 | Kernel 4.14.357-openela | VERIFIED | Boot trên máy, `uname`; build từ `/root/lineageos-src/kernel/xiaomi/sm6150` |
| 2 | Kernel config fragment | VERIFIED (một phần) | `kernel/novalinux.config` gồm USB gadget, BT QCA, DRM fbdev, UVC; config đầy đủ nằm ngoài repo |
| 3 | Device Tree | PARTIAL | DTB lấy từ OTA violet, không có DTS trong repo; BT thiếu regulator/reset GPIO theo `docs/bluetooth.md` |
| 4 | Boot image | VERIFIED | `out/boot-novalinux.img` build 2026-12-10, Android header v2 |
| 5 | Initramfs hệ thống | VERIFIED | Alpine 3.25 + overlay, boot tới launcher; build lại thành công |
| 6 | Root filesystem | PARTIAL | Toàn bộ root nằm trong initramfs; `/opt` trên userdata; chưa có rootfs partition riêng |
| 7 | Recovery | PARTIAL | `out/recovery-novalinux.img` (2026-12-09), UI + flash-image có xác minh; chưa build lại trong audit |
| 8 | DRM/KMS | VERIFIED | Page flip + dumb buffer; UI chạy 1080×2340 |
| 9 | Launcher / Nova Shell | PARTIAL | Home, Control Center, Settings, Files, Music, Recents, keyboard (Telex tiếng Việt); chưa tách khỏi app store/QEAF |
| 10 | QEAF Runtime | VERIFIED (một phần) | Chạy `.qeapp` v6 thật trên máy; host test có trong repo; chưa có sandbox/quyền hệ thống |
| 11 | Ứng dụng hiện có | PARTIAL | QEAF demo/productlist, browser, camera UVC, recovery UI |
| 12 | Wi-Fi | VERIFIED | WCN3990 + QRTR/WLFW + qcacld + wpa_supplicant; đã nối mạng thật |
| 13 | Bluetooth | BLOCKED | Chip trả lời HCI thô, nhưng không có controller khả dụng; thiếu đường firmware/regulator phù hợp |
| 14 | Audio nội bộ | BLOCKED | Không có soundcard; ADSP/WCD937x/TAS2563 chưa lên |
| 15 | Audio A2DP | IMPLEMENTED | bluealsad chạy; chưa kiểm chứng vì BT không có controller |
| 16 | Camera nội bộ | BLOCKED | CamX cần HAL Android; không chạy trên musl initramfs |
| 17 | Camera UVC | IMPLEMENTED | `nova-camera` V4L2; chưa có webcam để đo trong audit |
| 18 | GPU Adreno 612 | BLOCKED (userspace) | kgsl node có; không có driver userspace/GLES; UI render CPU |
| 19 | Touchscreen | VERIFIED | NVT evdev `event1`; launcher dùng thật (theo tài liệu + hoạt động UI) |
| 20 | Power/battery | PARTIAL | Đọc pin/thermal tốt; không có quản lý sạc, suspend hệ thống bị tắt |
| 21 | Sensors | MISSING | Chỉ có PMIC VADC; không có accel/gyro/prox/light trong IIO |
| 22 | USB/storage | VERIFIED | RNDIS+ACM, userdata ext4, microSD watcher, MTP responder có mã |
| 23 | Modem/SIM | PARTIAL | Modem boot, QRTR/UIM probe từng đo được; không thoại/SMS/GNSS |
| 24 | Công cụ build/flash | PARTIAL | Build tay bằng bash; recovery flash có SHA-256 + đọc lại; chưa có `./nova` CLI, chưa có test tự động toàn hệ |

## 4. Blocker chính

1. **Bluetooth WCN3990**: `hci0` không lên controller; cần port chuỗi reset/baud/
   TLV firmware mainline và kiểm tra regulator/DT. Kéo theo A2DP/HFP.
2. **Audio nội bộ**: ADSP PDR báo service in-use nhưng không tạo soundcard;
   cần bring-up ACDB/APR và mixer.
3. **Camera nội bộ**: không thể dùng nếu không có HAL Android; hướng đúng là
   UVC hoặc viết pipeline V4L2/ISP riêng (rất lớn).
4. **GPU**: chỉ có node kgsl; chưa có userspace Mesa/GLES cho Adreno 612 trên
   kernel 4.14 → UI tiếp tục CPU.
5. **Không có Nova System/Framework**: mọi thứ chạy trực tiếp trong PID 1 +
   launcher; chưa có service manager, IPC bus, package manager, OTA.
6. **Bảo mật**: root dùng chung, SSH mật khẩu tĩnh, app không bị sandbox,
   store tải qua HTTP và chỉ kiểm SHA-256 (không chữ ký tin cậy).

## 5. Điều chưa kiểm chứng

- Chưa đo lại cảm ứng bằng thao tác tay trong audit này (UI vẫn phản hồi qua
  kênh debug).
- Chưa cắm webcam UVC, tai nghe BT, SIM để đo đường tương ứng.
- Chưa chạy `build/build_kernel.sh` và `build/make_recovery.sh` trong audit;
  kernel/recovery hiện dùng artifact sẵn có.
- Chưa có log chứng minh gọi thoại, SMS, GNSS, cảm biến chuyển động.
- Chưa có kiểm thử sạc/thermal dài hạn hoặc suspend/resume.

## 6. Kết luận Milestone 0

NovaLinux hiện là một hệ Linux di động **tối giản nhưng thật**: boot độc lập,
DRM/KMS, USB networking/SSH, Wi-Fi, lưu trữ, QEAF và bộ ứng dụng cơ bản hoạt
động. Nó **chưa** phải một hệ điều hành hoàn chỉnh theo mục tiêu: thiếu lớp
system/framework/service, sandbox, package/OTA, và một số driver quan trọng
(BT, audio nội bộ, camera nội bộ, GPU userspace, sensor).

Thứ tự ưu tiên đề xuất (chi tiết trong `DEVELOPMENT_ROADMAP.md`):

1. Ổn định hoá và tách lớp những gì đang chạy (không phá Wi-Fi/USB/UI).
2. Nova UI Toolkit + Nova Shell tách khỏi launcher nguyên khối.
3. Framework IPC + service manager tối giản, chuyển các nút UI sang API thật.
4. Package manager/Store có chữ ký; sau đó recovery/OTA.
5. Driver/firmware: BT → audio → sensor → camera → GPU.
