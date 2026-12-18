# Prompt — Đọc và ghi CHANGELOG khi sửa đổi lớn

Bạn là AI agent đang làm việc trên NovaLinux/LinuxViolet tại
`D:\os-system\LinuxViolet`. Hãy tuân thủ quy trình sau **mỗi khi chuẩn bị sửa
đổi lớn**:

## 1. Đọc trước khi sửa (bắt buộc)

Trước khi thiết kế/code, đọc:

1. `CHANGELOG/README.md` — quy ước log theo ngày/giờ.
2. File ngày gần nhất trong `CHANGELOG/` (ví dụ
   `CHANGELOG/2026-12-17.md`) và mọi entry liên quan đến khu vực sắp sửa.
3. Nếu có nhiều ngày, đọc các file gần đây liên quan (dùng `ls CHANGELOG`).
4. Với thay đổi build/flash/ABI, đọc thêm `.agents/nap-rom-recovery.md` và
   `CHANGELOG.md` để nắm hash/quy trình hiện hành.

Nếu chưa có file của ngày hôm nay, sao chép mẫu từ `CHANGELOG/_TEMPLATE.md`
thành `CHANGELOG/YYYY-MM-DD.md` (giờ Việt Nam `UTC+7`).

## 2. Xác định mức độ thay đổi

Coi là **sửa đổi lớn** nếu chạm vào bất kỳ mục nào sau đây:

- UI/UX toàn hệ thống, shell/launcher, Control Center, hoạt ảnh mở/đóng app
- Cử chỉ/input, NovaGesture, xoay màn hình, vùng biên
- QEAF runtime/ABI, clipboard, bàn phím dùng chung, dịch vụ OS
- Ứng dụng hệ thống (Files, Gallery, Camera, Calendar, Weather, Music, Browser,
  trình phát media)
- Build rootfs/boot/recovery, quy trình flash, cấu hình/trạng thái thiết bị
- Cấu trúc thư mục, quy ước tài liệu hoặc quy trình làm việc của agent

Sửa nhỏ (typo, comment, format thuần tuý) có thể bỏ qua hoặc ghi một dòng.

## 3. Ghi log sau khi hoàn tất (bắt buộc với sửa đổi lớn)

Sau khi code + build + kiểm thử xong, **thêm entry mới vào cuối file ngày**
`CHANGELOG/YYYY-MM-DD.md` (không sửa/xoá entry cũ):

```markdown
## HH:MM (UTC+7) — <tiêu đề ngắn, rõ hành vi đã thay đổi>

- **Loại:** lớn | nhỏ | hotfix
- **Người thực hiện:** <agent / người>
- **Phạm vi:** <shell / cử chỉ / app / build / docs / ...>
- **Tóm tắt:** <thay đổi gì và kết quả>
- **Nguyên nhân / bối cảnh:** <lỗi/yêu cầu/tài liệu tham khảo>

### Thay đổi chính
- <file:line / hàm / hành vi>

### Kiểm thử / bằng chứng
- <lệnh test + output thực tế; kịch bản đã chạy trên máy thật>
- <phần chưa test / hạn chế đã biết>

### Build / flash (nếu có)
- `<ảnh>` — sha256 `<hash>` — `<VERIFIED / chưa flash>`
- `<binary>` — sha256 `<hash>`

### Lưu ý / việc còn lại
- <ghi chú vận hành / việc kế tiếp>
```

Yêu cầu nội dung:

- Thời gian dùng `Asia/Ho_Chi_Minh (UTC+7)`, định dạng `HH:MM`; nếu cần đối
  chiếu log thiết bị có thể ghi thêm `(HH:MM UTC)`.
- Ghi **đúng những gì đã kiểm chứng** (test pass/fail, số đo, ảnh, hash thật).
  Không che giấu phần chưa test hoặc lỗi còn tồn tại.
- Nếu build/flash: ghi hash SHA-256 của ảnh/binary và trạng thái `VERIFIED`.
- Không ghi mật khẩu, token, API key, credential hoặc dữ liệu cá nhân.
- Nếu entry trước đó sai, không sửa trực tiếp; thêm entry mới ghi rõ
  "Đính chính entry lúc HH:MM".

## 4. Cập nhật tài liệu liên quan

- Nếu thay đổi làm đổi phiên bản/ABI/hành vi tổng thể, cập nhật thêm
  `CHANGELOG.md` (mục "Bản build mới nhất") và tài liệu trong `docs/`.
- Chỉ commit/push khi người dùng yêu cầu.

## 5. Checklist nhanh

- [ ] Đã đọc `CHANGELOG/README.md` + file ngày gần nhất + entry liên quan.
- [ ] Đã xác định đây là sửa đổi lớn.
- [ ] Đã code, build, test thực tế (ghi rõ phần chưa test nếu có).
- [ ] Đã thêm entry mới vào cuối `CHANGELOG/YYYY-MM-DD.md` với giờ UTC+7.
- [ ] Đã ghi hash build/flash và trạng thái `VERIFIED` (nếu có).
- [ ] Đã cập nhật `CHANGELOG.md`/`docs/` nếu cần.
