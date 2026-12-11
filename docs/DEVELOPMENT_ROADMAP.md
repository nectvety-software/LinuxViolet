# DEVELOPMENT ROADMAP — NovaLinux (violet)

Lộ trình bám theo master plan 7 milestone. Trạng thái dưới đây phản ánh audit
2026-12-10; không milestone nào được đánh hoàn thành nếu chưa có test trên máy
thật (trừ mục ghi rõ "host-only").

Quy ước: **M0..M7**; mỗi mục có Deliverable, Acceptance (điều kiện nghiệm
thu), Blockers.

## MILESTONE 0 — FULL AUDIT (hoàn thành 2026-12-10)

Deliverable:

- `PROJECT_AUDIT.md`, `ARCHITECTURE.md`, `HARDWARE_COMPATIBILITY.md`,
  `DRIVER_STATUS.md`, `FIRMWARE_INVENTORY.md`, `BUILD_SYSTEM.md`,
  `SECURITY_DESIGN.md`, `DEVELOPMENT_ROADMAP.md`.
- Bằng chứng runtime: kernel/DRM/USB/SSH/Wi-Fi/pin/storage; build lại UI +
  initramfs + boot image (không flash).

Acceptance:

- Mỗi thành phần có trạng thái và nguồn bằng chứng.
- Blocker chính được liệt kê, không suy đoán phần cứng.
- Artifact build có SHA-256; không làm thay đổi máy.

Kết quả: đạt. Blocker lớn: BT, audio nội bộ, camera nội bộ, GPU userspace,
Nova System/Framework, bảo mật/OTA.

## MILESTONE 1 — NOVA UI 2.0

Mục tiêu: giao diện điện thoại hoàn chỉnh, tách khỏi launcher nguyên khối,
nhưng vẫn render CPU và không phá tính năng đang chạy.

Deliverable (thứ tự thực hiện):

1. `libnova-ui` API tối thiểu: theme, spacing, text (UTF-8; tiếng Việt có
   dấu vẽ trực tiếp, ký tự Latin khác qua chuyển tự), button/label/card/list/
   scroll, hit-test; giữ tương thích `nova-ui.c`.
2. Home Screen: widget, đồng hồ/ngày, dock, search, cử chỉ.
3. Lock Screen: đồng hồ lớn, pin, thông báo, mở khoá, timeout.
4. Control Center: Wi-Fi/BT/mobile/airplane/brightness/volume/torch/battery
   saver/rotation; mỗi nút gọi đúng trạng thái thật, không nút giả.
5. App Launcher: lưới, tìm kiếm, ghim, thông tin app, cài/gỡ (dùng store
   hiện có trước, package manager sau).
6. Recent Apps: danh sách app đang chạy/đã chạy, đóng, khôi phục.
7. Settings: mạng, màn hình, âm thanh, pin, bộ nhớ, ứng dụng, bảo mật,
   trợ năng, giao diện, developer, cập nhật, thông tin thiết bị.
8. Notification Center: hàng đợi thông báo nội bộ trước (chưa cần daemon).

Acceptance:

- Build aarch64 + preview host; UI chạy trên máy 1080×2340.
- Không hồi quy: mở app, Wi-Fi, USB/SSH, browser, camera scan.
- Mọi nút Control Center/Settings đổi trạng thái thật và đọc lại được.
- Không thêm dependency nặng; RAM launcher không tăng quá mức đã đo.
- Có ảnh chụp/preview cho từng màn hình chính.

Blockers: chưa có IPC/service cho Wi-Fi/BT/power → giai đoạn đầu vẫn gọi
script/sysfs như hiện tại, sau đó thay bằng service ở M2.

## MILESTONE 2 — NOVA FRAMEWORK

Deliverable:

1. `libnova-core`: logging, config, lỗi, version.
2. IPC bus Unix socket + peer credential; message có version.
3. `nova-serviced`: start/stop/status, dependency, restart policy, log.
4. Tối thiểu 3 service thật: `nova-networkd` (bọc wifi-up/wifi-join),
   `nova-powerd` (pin/thermal/backlight), `nova-bluetoothd` (bọc BlueZ).
5. Window manager tối giản: một foreground app + overlay (control center,
   notification), chuyển app có animation CPU.
6. QEAF compatibility: app hiện có vẫn chạy; thêm API lifecycle/permission
   qua service.

Acceptance:

- Launcher không còn tự chạy `wifi-up.sh`/`btattach` trực tiếp.
- Service restart không làm mất UI; log/health check có.
- IPC có kiểm tra UID; app không thể gọi service không được phép.
- Không phá QEAF ABI v6; test app productlist/rustv6.

Blockers: chưa có rootfs cập nhật được → service mới vẫn nằm trong initramfs;
cần build lại boot để thử.

## MILESTONE 3 — DRIVER & FIRMWARE

Thứ tự ưu tiên (không đổi): BT → audio → sensor → camera → GPU.

1. **BT WCN3990**: chứng minh `qca_setup` hoàn tất, BD_ADDR ổn định; nếu
   không, port mainline; kiểm tra regulator/DT; sau đó HID (chuột/phím) và
   A2DP.
2. **Audio nội bộ**: ADSP PIL + APR, soundcard, mixer, loa/mic/headphone.
3. **Sensors**: accel/gyro/prox/light nếu DT/driver có; nếu không, ghi rõ
   không hỗ trợ.
4. **Camera**: UVC là đường chính; camera nội bộ chỉ khi có HAL/pipeline.
5. **GPU**: đánh giá Mesa/Adreno 612 trên 4.14; nếu không khả thi, giữ CPU và
   ghi quyết định.

Acceptance mỗi driver: log trước/sau, lệnh kiểm tra, tiêu chí pass, ảnh
chụp/âm thanh/thiết bị thật. Không đánh VERIFIED nếu chỉ thấy node.

## MILESTONE 4 — NOVA SYSTEM

1. Rootfs có thể cập nhật (partition riêng hoặc overlay có version).
2. `nova-init` + service manager thay dần shell init.
3. `nova-device-manager`, `nova-storaged`, `nova-securityd`.
4. Package manager: cài/gỡ/cập nhật, dependency, version, rollback.
5. Application lifecycle + quyền gắn UID.

Acceptance: cài/gỡ app không cần SSH; store dùng package manager; reboot vẫn
giữ app/state; lỗi service không làm mất boot.

## MILESTONE 5 — RECOVERY & OTA

1. Recovery UI độc lập: thông tin, phân vùng, chẩn đoán, factory reset,
   backup/restore, repair boot, cài update, log.
2. OTA: kiểm version, tải, chữ ký, SHA-256, cài an toàn, boot thử, rollback.
3. Giữ `restore-lineage` cho tới khi recovery mới được kiểm chứng.

Acceptance: cập nhật từ bản A sang B rồi rollback A thành công trên máy;
mọi lần ghi có SHA-256 + đọc lại; không mất dữ liệu `/opt`.

## MILESTONE 6 — APPLICATION ECOSYSTEM

1. QEAF SDK hoàn chỉnh: tạo app, đóng gói, ký, test host.
2. Native ARM64 app + system app (Files, Terminal, Browser, Gallery, Music,
   Video, Camera, Calculator, Clock, Calendar, Store, System Monitor).
3. Nova Store + quyền/chữ ký.
4. Tài liệu API, ví dụ, unit test.

Acceptance: 10 app mẫu cài/gỡ/chạy; app không có quyền bị từ chối đúng;
không app nào chạy root ngoài hệ thống.

## MILESTONE 7 — STABLE RELEASE

1. Test dài hạn: pin, nhiệt, memory leak, Wi-Fi reconnect, USB.
2. Test nâng cấp/rollback/recovery.
3. Test phần cứng theo bảng compatibility.
4. Chuẩn bị release: manifest, hash, ghi chú hạn chế.

Acceptance: đạt checklist master plan; camera/SIM/modem/GNSS ghi rõ trạng
thái, không tuyên bố hỗ trợ nếu chưa test.

## Thứ tự công việc đề xuất ngay sau audit

1. `nova` CLI wrapper + build manifest hash (rủi ro thấp, tăng tái lập).
2. Siết truy cập SSH (khoá thay mật khẩu tùy chọn) + cảnh báo dev.
3. Tách `libnova-ui` bước 1 và port Home/Control Center; giữ launcher cũ làm
   fallback.
4. Services tối thiểu (network/power) + IPC; chuyển nút UI sang API.
5. Chứng minh BT hoặc tuyên bố blocked có log; song song audio chẩn đoán.

## Mẫu báo cáo milestone

```
Milestone:
Mục tiêu:
Thay đổi (file + dòng):
Build: commit, lệnh, SHA-256 artifact
Test host:
Test máy thật: lệnh + output
Hồi quy:
Lỗi còn tồn tại:
Điều kiện nghiệm thu: đạt/chưa
```

Không chuyển milestone khi mục "Điều kiện nghiệm thu" chưa đạt.
