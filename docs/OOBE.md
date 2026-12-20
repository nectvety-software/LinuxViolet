# OOBE - thiết lập ban đầu

OOBE (Out-Of-Box Experience) là chuỗi màn hình thiết lập chạy **trước khi vào
home**, ngay khi shell khởi động và chưa có marker hoàn tất. Code nằm ở
`tools/shell-vq/screens_oobe.c` (UI + state), keypad dùng chung
`screens_oobe.c`/`keypad_ui.c`, và được kích hoạt từ `nova-shell-vq.c`.

## 1. Kích hoạt

```c
/* nova-shell-vq.c:2093 */
if(access("/opt/state/oobe_done", F_OK) != 0)
    vq_oobe_begin();
```

Khi thiết lập xong, `ob_finish()` ghi `/opt/state/oobe_done = 1`.

Chạy lại:

- Console native: `oobe` (xem trạng thái) / `oobe reset` (xoá marker rồi
  reboot).
- Hoặc ghi debug command của shell: `write /opt/state/debug/cmd oobe`
  (shell sẽ mở OOBE ngay, không cần reboot).

## 2. Chuỗi bước (12 màn)

| # | Bước | Nội dung | Lưu khi xong |
|---|---|---|---|
| 0 | `OB_WELCOME` | Giới thiệu NovaLinux, nút Get started | - |
| 1 | `OB_LANG` | Ngôn ngữ (English / Tiếng Việt / ...) | `/opt/state/lang`, `kb_vi` |
| 2 | `OB_REGION` | Khu vực/quốc gia | `/opt/state/region` |
| 3 | `OB_LAYOUT` | Bố cục bàn phím | `/opt/state/kb_layout` |
| 4 | `OB_TZ` | Múi giờ (áp dụng ngay) | `/opt/state/tzi`, `tz` |
| 5 | `OB_NET` | Trạng thái Wi-Fi/IP, nút mở trang Wi-Fi | - |
| 6 | `OB_UPD` | Phiên bản, giấy phép mã nguồn mở, chấp nhận license | `/opt/state/license_ack` |
| 7 | `OB_IDENT` | Tài khoản cục bộ (không cần tài khoản online) | `/opt/state/owner=local` |
| 8 | `OB_PIN` | Đặt mã PIN 4 số (có thể Skip) | `/opt/state/pin_sha256` |
| 9 | `OB_RESTORE` | Dò backup trong `/opt/backups` + thẻ nhớ | - |
| 10 | `OB_PRIVACY` | 4 công tắc: Diagnostic data, Location services, Personalization, Device linking | `/opt/state/{diag,location,persona,devlink}` |
| 11 | `OB_DONE` | "You're all set" | `/opt/state/oobe_done=1` |

Nút Back/Next ở mọi bước (trừ bước PIN/Done); bước PIN dùng keypad Material
chung với màn khoá (mã 4 số, 2 giai đoạn nhập/confirm).

## 3. Đối chiếu với mô tả OOBE kiểu Windows

| Yêu cầu | Trạng thái hiện tại |
|---|---|
| Ngôn ngữ, khu vực, bàn phím, múi giờ | **Có** (4 bước riêng) |
| Kết nối mạng | **Có một phần**: hiển thị trạng thái và mở trang Wi-Fi; OOBE không tự cấu hình Wi-Fi |
| Kiểm tra cập nhật | **Chưa**: NovaLinux không có dịch vụ OTA; bước chỉ hiển thị phiên bản + license |
| Kích hoạt bản quyền/dịch vụ | **Chưa**: chỉ có license acknowledgement |
| Tài khoản người dùng | **Có một phần**: chỉ tài khoản cục bộ, chưa có đăng nhập online |
| PIN / Windows Hello | **PIN có**; Face ID **chưa** mời đăng ký trong OOBE |
| Khôi phục backup | **Chỉ dò** và hiển thị; chưa phục hồi |
| Quyền riêng tư & trải nghiệm | **Có** 4 công tắc, lưu state |

## 4. Trên Nova Native

OOBE thuộc shell VQGraphies nên chạy giống trên nền native. Trong ảnh test
hiện tại `/opt` là userdata cũ đã có `oobe_done` nên OOBE bị bỏ qua; trên máy
mới (userdata trắng) nó sẽ chạy trước home.

Muốn thử OOBE mà không mất state: dùng `write /opt/state/debug/cmd oobe` từ
console (mở lại wizard ngay trong phiên), không xoá marker.

## 5. Việc còn lại

1. Mời đăng ký Face ID (nếu đã có PIN) trong OOBE.
2. Phục hồi backup thật trong bước Restore.
3. Khi có dịch vụ cập nhật: nút kiểm tra cập nhật thật thay cho license-only.
4. Trang Wi-Fi trong OOBE cần Wi-Fi UI hoạt động trên native.
