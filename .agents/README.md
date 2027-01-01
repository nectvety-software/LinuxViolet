# .agents — Luật làm việc cho AI Agent (LinuxViolet)

Thư mục này chứa các quy tắc/prompt bắt buộc cho AI agent khi làm việc trên
NovaLinux/LinuxViolet.

## Danh sách

- [`nap-rom-recovery.md`](nap-rom-recovery.md) — quy trình nạp ROM/recovery,
  nguyên tắc an toàn phân vùng, cách xác minh `VERIFIED`.
- [`prompts/ghi-changelog.md`](prompts/ghi-changelog.md) — **prompt bắt buộc**
  đọc CHANGELOG trước khi sửa đổi lớn và ghi entry mới sau khi kiểm thử.
- [`prompts/nova-native-no-alpine.md`](prompts/nova-native-no-alpine.md) —
  **quy tắc bắt buộc** cho mọi việc trên Nova Native Userspace: không thêm
  Alpine (minirootfs/apk/BusyBox/musl từ APK), daemon ngoài phải build từ
  source upstream với musl/zig của dự án, giữ ABI QEAF và khả năng boot cũ.
- [`prompts/nova-drivers-firmware.md`](prompts/nova-drivers-firmware.md) —
  prompt cập nhật driver/firmware cho OS mới: ánh xạ feature phần cứng sang
  giao diện kernel, nguồn driver/firmware, quy trình test và tiêu chí nghiệm thu.
- [`prompts/font-no-pixel-prompt.md`](prompts/font-no-pixel-prompt.md) —
  **quy tắc font mới (2026-12-20):** mặc định dùng font outline/TrueType cho
  giao diện ứng dụng; **không dùng font pixel/bitmap/8×8/8×16 khi thiết kế**
  trừ khi nhà phát triển yêu cầu rõ ràng (ghi rõ phạm vi ngoại lệ); UI phải
  theo cài đặt OS LinuxViolet (`font_family`, `font_scale`, `font_weight`,
  `font_italic` — xem `docs/fonts.md`), QEAF chỉ nhận cỡ chữ qua
  `qeaf_font_scale_percent()` (85–150).
- [`prompts/responsive-ui-prompt.md`](prompts/responsive-ui-prompt.md) —
  **quy tắc Responsive UI (2026-12-31):** app phải full bề ngang 1080×2340,
  bắt đầu dưới thanh trạng thái (24 dp), chừa safe-bottom cho home indicator
  (`nv_hi_default_safe_bottom` / `nv_gesture_strip_height`); QEAF canvas do
  `qeaf_host_view_rect()` trong `qeaf_host.c` quyết định (dùng chung với map
  chạm ở `qeaf-run.c`), không letterbox; cách chụp framebuffer bằng
  `tools/debug/drmshot.c` để kiểm chứng.
- [`prompts/bao-mat-va-gles.md`](prompts/bao-mat-va-gles.md) —
  **quy tắc mới (2027-01-01):** vân tay `nova-fingerprint` (một daemon duy
  nhất giữ trustlet, DB `/opt/state/fingerprint/db.bin`, test
  `SHELL_FACEID_TEST`), Kho bảo mật `nova-vault` (crypto tự viết, PIN bọc
  master key, hook `vq_pin_ok_hook`/`vq_vault_lock_on_lock`, test
  `selftest`/`VAULT_TEST`/`GALLERY_VAULT_TEST`) và OpenGL ES/EGL qua Mesa
  **Zink + Turnip-KGSL** (`VQG_BACKEND=gles`, không dùng freedreno; UI mặc định
  CPU vì GPU+readback chậm hơn; engine build cần `-I tools/vqgraphies/src`).
- [`prompts/fm-radio.md`](prompts/fm-radio.md) —
  **quy tắc mới (2027-01-02):** Đài FM WCN3990 dùng **FM-HCI trên UART BT**
  (`0x11` lệnh / `0x14` event, wake `0xFD` khi idle), mux trong `hci_qca`,
  driver V4L2 `qca-fm` (`/dev/radio0`, `CONFIG_RADIO_QCA_FM=y`, nguồn
  `kernel/fm/`), tiền nạp `qca-fwload` (patch 0x0002 + NVM sửa tag 17) chạy
  trong `init` trước `btattach`; ảnh `out/boot-novalinux-fm.img` chưa flash.

## Luật CHANGELOG (bắt buộc với sửa đổi lớn)

1. **Trước khi sửa đổi lớn:** đọc `CHANGELOG/README.md`, file ngày gần nhất
   trong `CHANGELOG/`, và các entry liên quan đến khu vực sẽ sửa. Nếu chưa có
   file hôm nay, dùng `CHANGELOG/_TEMPLATE.md`.
2. **Sau khi kiểm thử xong:** thêm entry mới vào **cuối**
   `CHANGELOG/YYYY-MM-DD.md` theo giờ `Asia/Ho_Chi_Minh (UTC+7)`, ghi rõ thời
   gian, phạm vi, thay đổi chính, bằng chứng test thực tế, hash build/flash và
   phần chưa kiểm chứng (nếu có).
3. **Không sửa/xoá entry cũ**; nếu sai thì thêm entry đính chính.
4. Sửa đổi lớn gồm: UI/UX toàn hệ thống, shell/launcher, Control Center, hoạt
   ảnh, cử chỉ/input, xoay màn hình, QEAF runtime/ABI, dịch vụ OS, app hệ
   thống, build rootfs/boot/recovery, flash/trạng thái thiết bị, quy trình
   agent/tài liệu. Sửa nhỏ (typo/comment/format) có thể ghi gọn hoặc bỏ qua.
5. Không ghi mật khẩu, token, API key, credential hay dữ liệu cá nhân vào log.
6. Nếu thay đổi lớn làm đổi phiên bản/ABI/hành vi tổng thể, cập nhật thêm
   `CHANGELOG.md` và tài liệu trong `docs/`.
