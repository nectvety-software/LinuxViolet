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
- Không phá QEAF ABI v2–v9 (v6 prefix bất biến); test app productlist/rustv6
  và các probe v7/v8/v9.

Blockers: chưa có rootfs cập nhật được → service mới vẫn nằm trong initramfs;
cần build lại boot để thử.

## MILESTONE 3 — DRIVER & FIRMWARE

Thứ tự ưu tiên (không đổi): BT → audio → sensor → camera → GPU.

1. **BT WCN3990**: xong `qca_setup` + quét LE + BD_ADDR ổn định
   (`docs/bluetooth.md` §7); còn ghép đôi thật, rồi HID (chuột/phím) và A2DP.
2. **Audio nội bộ**: ADSP PIL + APR, soundcard, mixer, loa/mic/headphone.
3. **Sensors**: accel/gyro/prox/light nếu DT/driver có; nếu không, ghi rõ
   không hỗ trợ.
4. **Camera**: UVC là đường chính; camera nội bộ chỉ khi có HAL/pipeline.
5. **GPU**: đánh giá Mesa/Adreno 612 trên 4.14; nếu không khả thi, giữ CPU và
   ghi quyết định. **Đã đánh giá 2026-12-22/2027-01-01:** Turnip KGSL +
   Vulkan loader + Mesa Zink/EGL/GLES2 chạy thật (OpenGL ES 3.2 qua Zink);
   đường UI GPU qua readback chậm hơn CPU nên UI vẫn CPU, chờ dma-buf→KMS
   (`docs/GPU_CPU_AUDIT_2026-12-31.md` §6).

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

## Hardware roadmap (audit 2026-12-16)

Chi tiết trạng thái: `HARDWARE_AUDIT.md`; cách port từng driver:
`DRIVER_PORTING_GUIDE.md`; test: `HARDWARE_TEST_PLAN.md`. Độ phức tạp:
S < 1 ngày, M 1–3 ngày, L 1–2 tuần, XL > 2 tuần (ước lượng kỹ thuật, cần đo lại).

### H0 — Hardware audit (HOÀN THÀNH 2026-12-16)

- Mục tiêu: kiểm kê toàn bộ phần cứng, đối chiếu source/.config/DT/runtime.
- Deliverable: 7 tài liệu audit + `tools/diagnostics/`.
- Nghiệm thu: mỗi mục có mức bằng chứng E1–E8, không mục nào VERIFIED chỉ vì có node.
- Độ phức tạp: M (đã xong).

### H1 — Kernel & Device Tree hygiene

- Mục tiêu: cấu hình kernel tái lập được và DT chính xác trước khi đụng driver.
- Công việc: đưa `.config` đầy đủ + hash vào build manifest; kiểm `CONFIG_NFC`
  vs `NFC_NQ`; thêm GPIO reset/enable BT; thêm node watchdog/IR nếu có;
  rà các `=m` thừa; giữ `sleep_disabled` có kiểm soát.
- File: `build/build_kernel.sh`, `kernel/novalinux.config`, DTS
  (`violet-sm6150*.dtsi` trong kernel tree ngoài repo).
- Dependency: có boot image dự phòng + recovery.
- Rủi ro: DT sai làm mất touch/display; luôn giữ `boot-novalinux.prev.img`.
- Nguồn: LineageOS kernel sm6150 (lineage-24.0), mainline `talos.dtsi`.
- Kiểm thử: `tools/diagnostics/audit-kernel.sh`; boot + touch + display + Wi-Fi.
- Nghiệm thu: kernel build lại tái lập; DT boot được; không hồi quy.
- Độ phức tạp: M.

### H2 — Wi-Fi & Bluetooth

- Mục tiêu: Wi-Fi ổn định mọi lần boot; BT có controller.
- Công việc: (a) thu log serial khi WCSS không lên, xử lý WLFW svc 69;
  (b) sửa IPA WDI partial header alloc; (c) BT: port `btqca`/`hci_qca`
  WCN3990 từ mainline vào 4.14, thêm GPIO reset, xác minh firmware TLV;
  (d) BlueZ A2DP/HID sau khi có controller.
- File: `rootfs-overlay/usr/bin/wifi-up.sh`, `kernel/qca-bt-init-speed.patch`,
  `tools/bt/*`, DTS BT node.
- Dependency: H1.
- Rủi ro: modem restart có thể reboot máy; BT sai GPIO có thể reset nhầm.
- Nguồn: LineageOS sm6150 kernel; mainline `drivers/bluetooth/btqca.c`,
  `hci_qca.c`; firmware `qca/crbtfw21.tlv`, `qca/crnv21.bin`.
- Kiểm thử: reboot 3 lần + DHCP; `bluetoothctl show`, scan, A2DP tone, HID.
- Nghiệm thu: Wi-Fi có IP ≤2 phút cả 3 lần; BT controller có BD_ADDR; A2DP phát.
- Độ phức tạp: L (BT), M (Wi-Fi polish).

### H3 — GPU & Display

- Mục tiêu: tăng tốc GPU thật hoặc chốt quyết định CPU; display PM ổn.
- Công việc: đánh giá Mesa freedreno A612 + kgsl trên 4.14 (khả năng chỉ
  mainline msm); thử `libGLESv2`/DRI driver; đo FPS/CPU trước-sau; display
  suspend/resume, brightness, rotation.
- File: `build/make_rootfs.sh` (package GLES), `tools/ui-kit/nova-ui.c`.
- Dependency: H1; có phép đo.
- Rủi ro: Mesa cần kernel ABI mới; nếu không khả thi, giữ CPU và ghi quyết định.
  **Trạng thái 2027-01-01:** không cần kernel ABI mới — Turnip KGSL (Vulkan) +
  Mesa Zink cho OpenGL ES 3.2 đã chạy; UI GPU cần dma-buf→KMS thay
  `glReadPixels` (đo 21–24 FPS GPU vs 69 FPS CPU ở 720×1560).
- Nguồn: Mesa freedreno (A612 thuộc a6xx_gen1_low), mainline drm/msm A612
  series; LineageOS kgsl.
- Kiểm thử: `eglinfo`/`glmark` nếu có; FPS UI.
- Nghiệm thu: có số đo; không hồi quy UI.
- Độ phức tạp: L–XL.

### H4 — Audio & Camera

- Mục tiêu: loa ngoài + mic hoạt động; camera capture thật (nếu khả thi).
- Công việc: nối TAS2563 vào machine driver/dai-link; test mic; ACDB cal;
  camera `camctl capture` qua serial (rủi ro treo); nếu ổn, viết app capture.
- File: DTS audio, `rootfs-overlay/usr/bin/audio-route`, `tools/camera/*`.
- Dependency: H1, H2 (một phần).
- Rủi ro: camera capture có thể treo kernel; thử khi có serial.
- Nguồn: mainline `sound/soc/codecs/wcd937x.c`, `tas2781`; CAMSS SM6150
  (mainline raw RDI only); LineageOS techpack/audio.
- Kiểm thử: tone loa, ghi âm mic, tai nghe không hồi quy; RAW10 frame hợp lệ.
- Nghiệm thu: loa nghe được; mic ghi được; camera capture (hoặc quyết định
  “không hỗ trợ” có bằng chứng).
- Độ phức tạp: L (audio), XL (camera).

### H5 — Sensors & Power

- Mục tiêu: cảm biến cơ bản, pin/suspend đáng tin.
- Công việc: xác định IC cảm biến (LSM6DS3C/STK3X3X khả dĩ), viết/adapt IIO
  driver hoặc dùng SSC; daemon cảm biến; sửa QG (OCV, `ocv-timer-expiry-min`);
  test suspend/resume + đo dòng idle.
- File: kernel IIO driver, DTS, `tools/hw/nova-hw.c`, `rootfs-overlay/init`.
- Dependency: H1.
- Rủi ro: IC không đúng → cần teardown/log; suspend có thể không wake.
- Nguồn: `st_lsm6dsx`, `stk3310`, pmOS SSC notes, LineageOS sensor blobs.
- Kiểm thử: đọc mẫu accel/light, xoay màn hình; suspend 10 phút rồi wake.
- Nghiệm thu: ít nhất accel + light đọc được; suspend/wake 3/3; mức dòng đo được.
- Độ phức tạp: L.

### H6 — Modem & Telephony

- Mục tiêu: SIM nhận, SMS, data; voice nếu khả thi.
- Công việc: đóng gói `libqmi`/`ModemManager ≥1.18` (hoặc oFono), rmnet data,
  giải mã card status, APN, kiểm tra QMI LOC cho GNSS.
- File: rootfs packages, `/etc/ModemManager`, `tools/telephony/*`.
- Dependency: H2 (modem/QRTR), H4 (voice cần audio).
- Rủi ro: modem crash có thể reboot; không có VoLTE trên Linux dễ dàng.
- Nguồn: ModemManager NEWS 1.18 (voice QMI), libqmi, pmOS qrtr init scripts.
- Kiểm thử: `mmcli -m 0`, `--signal`, SMS gửi/nhận, `curl` qua LTE, cuộc gọi.
- Nghiệm thu: SIM nhận; SMS; data. Voice: ghi rõ đạt/không + lý do.
- Độ phức tạp: L–XL.

### H7 — Hardware integration & long-term validation

- Mục tiêu: ổn định dài hạn và tài liệu hoá.
- Công việc: soak reboot, pin idle 24 h, reconnect Wi-Fi, MTP copy lớn, thermal
  throttling, memory leak, recovery/rollback; cập nhật `HARDWARE_TEST_PLAN.md`.
- Dependency: H1–H6.
- Nghiệm thu: checklist `HARDWARE_TEST_PLAN.md` đạt; mọi mục UNKNOWN được nêu.
- Độ phức tạp: M.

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
