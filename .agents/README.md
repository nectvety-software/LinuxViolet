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
- [`prompts/camera-bringup.md`](prompts/camera-bringup.md) — **camera Qualcomm (2026-12-23):** do truoc roi moi sua, chi link sensor + ISP trong `CAM_REQ_MGR_LINK`, khong them bus-RD cho `vfe170` (gay lap logo), DT camera nam o phan vung `dtbo` chu khong phai boot image, va quy trinh nap/cuu may qua recovery + `flash-image`.
- [`prompts/clipboard-integration.md`](prompts/clipboard-integration.md) — **clipboard dùng chung (2026-12-23):** OS đã có sẵn engine chọn/copy của trình duyệt; app mới chỉ thêm 4 lời gọi `nv_clip_os_*`, không tự viết copy/paste, không đổi contract v2, kích hoạt toàn OS qua `clipboard.d/cmd`; skill: `.opencode/skills/novalinux-clipboard`.
- [`prompts/font-no-pixel-prompt.md`](prompts/font-no-pixel-prompt.md) —
  **quy tắc font mới (2026-12-20):** mặc định dùng font outline/TrueType cho
  giao diện ứng dụng; **không dùng font pixel/bitmap/8×8/8×16 khi thiết kế**
  trừ khi nhà phát triển yêu cầu rõ ràng (ghi rõ phạm vi ngoại lệ); UI phải
  theo cài đặt OS LinuxViolet (`font_family`, `font_scale`, `font_weight`,
  `font_italic` — xem `docs/fonts.md`), QEAF chỉ nhận cỡ chữ qua
  `qeaf_font_scale_percent()` (85–150).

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
