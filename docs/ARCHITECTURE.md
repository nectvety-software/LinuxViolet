# ARCHITECTURE — NovaLinux (violet)

Tài liệu mô tả kiến trúc **hiện tại** (đo từ mã nguồn và thiết bị) và kiến
trúc **đích** theo master plan, kèm khoảng trống và nguyên tắc chuyển đổi.
Không có thành phần nào trong mục "đích" được coi là đã tồn tại.

> **Trạng thái chuyển đổi (2026-12-20):** nhánh `feature/rust-native-userspace`
> đã boot **Nova Native Userspace** (Rust) trên Redmi Note 7 Pro **không có
> Alpine** - xem `NOVA_NATIVE_ARCHITECTURE.md`. Tài liệu này mô tả nhánh
> legacy Alpine vẫn được giữ để rollback; **mọi phát triển mới phải theo**
> `.agents/prompts/nova-native-no-alpine.md`: không thêm Alpine vào nhánh
> native.

## 1. Kiến trúc hiện tại (as-is)

```
+-------------------------------------------------------------+
| nova-launcher / nova-browser / nova-camera / recovery-ui     |
|   (mỗi app là một binary tĩnh, tự vẽ DRM/KMS, tự đọc evdev)  |
+-------------------------------------------------------------+
| tools/ui-kit: nova-ui.c  (DRM dumb buffer, page flip, evdev, |
|   gesture, capture region, text 8x16, backlight, input poll) |
+-------------------------------------------------------------+
| QEAF runtime: qeaf-run + qen_loader (module ARM64 freestanding) |
|   + qeaf-install (giải nén .qeapp/.vqea)                      |
+-------------------------------------------------------------+
| rootfs-overlay/init  = PID 1 (Alpine minirootfs trong       |
|   initramfs): mount, USB gadget, SSH, /opt, font, Wi-Fi, BT, |
|   BlueZ/BlueALSA, audio-probe, vòng lặp launcher             |
+-------------------------------------------------------------+
| Kernel 4.14.357-openela + vendor DTB (từ OTA violet)        |
|   DRM/KMS, evdev, icnss/qcacld, hci_qca, techpack audio,    |
|   USB gadget, UVC, kgsl (node), QRTR/GLINK, PIL            |
+-------------------------------------------------------------+
| Hardware: SM6150, AMOLED 1080x2340, NVT touch, WCN3990,     |
|   WCD937x/TAS2563, Adreno 612, eMMC, modem                 |
+-------------------------------------------------------------+
```

Đặc điểm:

- **Không có rootfs partition riêng**: Alpine userspace nằm trong initramfs;
  `/opt` (userdata, ext4) giữ app, state, Wi-Fi config, Bluetooth pairing.
- **Không có hệ thống service độc lập**: PID 1 khởi động mọi thứ bằng shell;
  Wi-Fi/BT/audio là các tiến trình nền rời.
- **Mỗi app tự quản lý cửa sổ**: không compositor, không window manager; chỉ
  một app toàn màn hình tại một thời điểm. Chuyển app do launcher `fork/exec`
  (không Binder/ATMS); quy trình chi tiết từ chạm icon đến khung hình QEAPP
  ở [qeaf.md](qeaf.md) mục 6.
- **UI CPU**: mọi pixel vẽ bằng CPU vào dumb buffer 32bpp; chưa dùng GPU.
- **QEAF**: module ARM64 native freestanding (không phải bytecode/VM) gọi
  bảng `qeaf_app_api_v6`; quyền mới ở mức runtime (`request_permission`),
  chưa có kernel/userspace sandbox.

## 2. Kiến trúc đích (to-be)

Theo master plan, chia tầng với API rõ ràng:

```
Boot System
  └─ Kernel + DT + drivers + firmware
Device Layer
  └─ hardware config, driver/firmware manager, device services
Nova System
  └─ nova-init, service manager, IPC bus, device/security/package/update manager
Nova Framework
  └─ core, graphics, window, input, audio, network, storage, power, app framework
Native Libraries
  └─ libnova-core/ui/render/input/audio/network/storage/device/power/media/
     security/package + libqeaf-runtime
Nova Shell
  └─ home, lock, launcher, control center, notification, settings
System Applications
  └─ files, terminal, browser, gallery, music, video, camera, calculator, clock,
     calendar, store, system monitor, package manager
Nova Recovery / Nova Developer Tools / Nova SDK
```

Nguyên tắc API:

- Ứng dụng thường **không** mở `/dev/*`, không ghi sysfs, không gọi driver.
- Mọi thao tác phần cứng đi qua framework → service → driver.
- IPC ưu tiên Unix Domain Socket, giao thức nhị phân có version; mỗi message
  có kiểm tra danh tính caller và quyền.

## 3. Ánh xạ thành phần hiện có → đích

| Hiện tại | Đích gần nhất | Ghi chú chuyển đổi |
|---|---|---|
| `tools/ui-kit/nova-ui.c` | `libnova-ui` + `libnova-render` + `libnova-input` | Tách DRM/evdev khỏi widget; thêm API vẽ có vùng (damage) |
| `tools/launcher/launcher.c` (~6k dòng) | Nova Shell + app framework | Không viết lại ngay; bóc từng màn hình thành app/module sau khi có IPC |
| `rootfs-overlay/init` | `nova-init` + service manager | Giữ init shell làm fallback trong giai đoạn chuyển |
| ~~`tools/browser`~~ | *(đã xoá 2026-12-23)* | Trình duyệt C cũ; OS chỉ còn Firefox (Gecko) ở `/opt/apps/org.mozilla.firefox` |
| `tools/camera` | System app Camera (UVC) | Giữ; thêm quyền camera |
| `tools/qeaf` | `libqeaf-runtime` + Application Loader | Giữ ABI v2–v11 (v6 prefix bất biến, v9 socket `net.internet`, v10 system overlay `ui.overlay`, v11 audio service `nova-audiod` + `audio.playback`/`audio.capture`); bọc lifecycle/quyền qua service |
| `wifi-up.sh`, `wifi-join` | `nova-networkd` | Chuyển logic ra daemon, không đổi chuỗi bring-up |
| `btattach`, BlueZ/BlueALSA | `nova-bluetoothd` | Giữ BlueZ làm backend giai đoạn đầu |
| `flash-image` (recovery) | Nova Recovery/OTA | Giữ công cụ đã có xác minh SHA-256 |

## 3.1 Device Layer (dịch vụ phần cứng) — hiện có và còn thiếu

Chuỗi bắt buộc cho mọi phần cứng:

```
Hardware → Kernel driver → Firmware → Linux subsystem
        → native userspace service → nova-hw / HAL → QEAF runtime / System UI
```

Không tầng nào được phụ thuộc bắt buộc vào Android framework/HAL/userspace.
Trạng thái từng thành phần (đối chiếu `HARDWARE_AUDIT.md` 2026-12-16):

| Thành phần đề xuất | Hiện tại | Trạng thái | Ghi chú |
|---|---|---|---|
| `nova-hw` | `tools/hw/nova-hw.c` | CÓ | CLI đọc/ghi sysfs: display, cpu, gpu, battery, thermal, usb, sleep, sensor, radio, storage |
| `nova-device` | chưa có | THIẾU | Có thể gộp vào `nova-hw status` trước khi tách daemon |
| `nova-driver` | chưa có | THIẾU | Driver built-in trong kernel; chưa cần quản lý động |
| `nova-firmware` | init symlink firmware | THIẾU | Cần inventory + hash + nguồn |
| `nova-power` | `init`, `nova-hw sleep`, menu nguồn | MỘT PHẦN | Suspend mới có, chưa test |
| `nova-audio` | `audio-route`, `audio-probe`, `bluealsad` | MỘT PHẦN | Tai nghe chạy; loa/mic chưa |
| `nova-camera` | `nova-camera` (UVC), `camctl` | MỘT PHẦN | Chưa có capture service nội bộ |
| `nova-network` | `wifi-up.sh`, `wifi-join`, `wpa_supplicant` | MỘT PHẦN | Wi-Fi chạy; IPA offload lỗi |
| `nova-bluetooth` | `btattach`, `bluetoothd`, `bluealsad` | MỘT PHẦN | Controller BLOCKED |
| `nova-sensors` | chưa có | THIẾU | Chưa có driver cảm biến bind |
| `nova-telephony` | `tools/telephony/qmi_uim_probe.c` | MỘT PHẦN | Chưa có ModemManager/oFono |
| `nova-diagnostics` | `tools/diagnostics/` (mới) | CÓ (script) | Audit read-only |

Nguyên tắc: không tạo hai daemon quản lý cùng một phần cứng. Khi một script
hiện có (ví dụ `wifi-up.sh`) đủ ổn định, bọc nó trong service thay vì viết lại.

## 4. Quyết định kiến trúc

1. **Không thay kernel ngay.** Kernel 4.14 vendor + DTB OTA là nền đã chạy
   được Wi-Fi/DRM/USB. Mọi thay đổi driver phải kèm log trước/sau.
2. **Initramfs tiếp tục là root tạm thời.** Chưa chuyển sang rootfs partition
   khi chưa có cơ chế cập nhật/rollback; `/opt` đã tách dữ liệu người dùng.
3. **CPU rendering là mặc định.** GPU chỉ được bật khi có driver userspace
   thật và phép đo hiệu năng; không chặn UI vào GPU.
4. **QEAF ABI v2–v9 bất biến; ABI v6 prefix đóng băng.** Mọi mở rộng (v7
   storage/tick, v8 shared OS services, v9 socket TCP/UDP `net.internet`)
   phải tương thích ngược; không sửa bảng API cũ.
5. **Service hoá từng bước.** Ưu tiên các daemon có ranh giới rõ (network,
   bluetooth, power) trước khi đụng vào UI.
6. **An toàn flash giữ nguyên.** Chỉ `boot`/`recovery` khi có xác nhận; mọi
   lần ghi phải SHA-256 + đọc lại; không ghi `userdata`/`modem`/calibration.

## 5. Khoảng trống kiến trúc (blocking)

- Chưa có IPC bus/service manager → chưa thể tách app khỏi driver.
- Chưa có window manager/compositor → không đa cửa sổ, không overlay.
- Chưa có package manager/OTA → cập nhật hệ thống vẫn là flash thủ công.
- Chưa có mô hình quyền gắn với UID/namespace → QEAF permission chỉ là
  kiểm tra trong runtime.
- Chưa có rootfs cập nhật được → mọi thay đổi userspace đều cần flash boot.

## 6. Tiêu chí chuyển kiến trúc an toàn

Một bước chỉ được coi là hoàn thành khi:

- Build tái lập được và artifact có SHA-256.
- Có test host (nếu có thể) **và** test trên máy thật.
- Không làm mất: boot, DRM, touch, USB/SSH, Wi-Fi, `/opt`, QEAF app hiện có.
- Có log chứng minh trước/sau cho driver/firmware liên quan.
- Có đường quay lại bản boot tốt đã lưu.
