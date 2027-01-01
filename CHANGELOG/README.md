# CHANGELOG — Nhật ký thay đổi theo ngày/giờ

Thư mục này là nhật ký thay đổi **theo thời gian** của NovaLinux/LinuxViolet.
Khác với [`../CHANGELOG.md`](../CHANGELOG.md) (tổng hợp theo phiên bản ABI/SDK
và các đợt tính năng lớn), mỗi lần cập nhật/sửa đổi lớn phải được ghi lại ở
đây với **ngày + giờ cụ thể**.

## Cấu trúc

```
CHANGELOG/
  README.md          # quy ước này
  _TEMPLATE.md       # mẫu entry
  YYYY-MM-DD.md      # nhật ký của ngày đó (giờ địa phương UTC+7)
```

## Quy tắc ghi log

1. **Thời gian:** dùng giờ Việt Nam `Asia/Ho_Chi_Minh (UTC+7)`, định dạng
   `HH:MM`; khi cần đối chiếu log thiết bị có thể ghi thêm `(HH:MM UTC)`.
   Ngày ghi theo file `YYYY-MM-DD.md` của ngày bắt đầu/hoàn tất thay đổi.
2. **File ngày:** nếu chưa có thì tạo mới từ `_TEMPLATE.md`; nếu đã có thì
   **thêm entry mới vào cuối file**, không sửa/xoá entry cũ. Nếu entry cũ sai,
   thêm entry mới ghi rõ "Đính chính entry lúc HH:MM".
3. **Mỗi lần sửa đổi lớn phải có entry**, gồm tối thiểu:
   - `## HH:MM (UTC+7) — <tiêu đề ngắn>`
   - Loại (`lớn` / `nhỏ` / `hotfix`), người/agent thực hiện, phạm vi
   - Tóm tắt + nguyên nhân/bối cảnh
   - Thay đổi chính (kèm đường dẫn file / hàm chính)
   - Kiểm thử/bằng chứng thực tế (output test, số đo, ảnh nếu có)
   - Build/flash nếu có (hash SHA-256, đã `VERIFIED` hay chưa)
   - Lưu ý / việc còn lại (không che giấu phần chưa test)
4. **Sửa đổi lớn** là bất kỳ thay đổi nào ảnh hưởng đến:
   - UI/UX toàn hệ thống, shell/launcher, Control Center, hoạt ảnh
   - Cử chỉ/input, cử chỉ đa hướng, xoay màn hình
   - QEAF runtime/ABI, clipboard, bàn phím dùng chung, dịch vụ OS
   - Ứng dụng hệ thống (Files/Gallery/Camera/Calendar/Weather/Music/Browser/trình phát)
   - Build rootfs/boot/recovery, quy trình flash, quyền/trạng thái thiết bị
   - Cấu trúc thư mục, quy ước tài liệu hoặc quy trình làm việc của agent
   Sửa nhỏ (typo, comment, format thuần tuý) có thể bỏ qua hoặc ghi gọn một dòng.
5. **Không ghi** mật khẩu, token, API key, credential hoặc dữ liệu cá nhân vào
   log.
6. Nếu thay đổi lớn đồng thời làm đổi phiên bản/ABI/hành vi tổng thể, cập nhật
   thêm [`../CHANGELOG.md`](../CHANGELOG.md) và tài liệu liên quan trong `docs/`.
7. **Agent AI bắt buộc** đọc file này + file ngày gần nhất + các entry liên
   quan **trước khi** bắt đầu sửa đổi lớn, và ghi entry mới ngay sau khi kiểm
   thử xong (cùng phiên làm việc). Prompt chi tiết ở
   [`../.agents/prompts/ghi-changelog.md`](../.agents/prompts/ghi-changelog.md).

## Các file hiện có

- [2026-12-17.md](2026-12-17.md) — backfill các thay đổi lớn trong ngày
  2026-12-17 (cử chỉ đa hướng/xoay màn hình, hoạt ảnh mở app/game theo
  Homo-OS, thiết lập thư mục CHANGELOG + prompt agent).
- [2026-12-18.md](2026-12-18.md) — ngày 2026-12-18: kéo thả Home Screen,
  sửa pin/icon Material, tối ưu phát video local + tích hợp
  `vqeafengine-plyr-0.1.0.vqe`.
- [2026-12-19.md](2026-12-19.md) — ngày 2026-12-19: tận dụng ngày 2026-12-18 muộn/đầu ngày 19 (UTC+7), tích hợp `org.novalinux.flashlight` (port `drv-power::flashlight`), sửa bật `led:switch_0|1`, nhiệt derate, shell/Control Center/màn hình khóa/`nova-hw`, build ảnh và hot-swap.
- [2026-12-30.md](2026-12-30.md) — ngày 2026-12-30: `nova-files` chọn nhiều tệp/thư mục từ menu 3 chấm + thao tác hàng loạt (sao chép, di chuyển, nén ZIP, xoá).
