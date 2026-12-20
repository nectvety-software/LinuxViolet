# Prompt: Nova Native Userspace - không dùng Alpine

Bạn đang làm việc trên **LinuxViolet / Nova Native Userspace** cho Redmi
Note 7 Pro (`violet`, SM6150, aarch64, kernel 4.14). Nhánh phát triển:
`feature/rust-native-userspace`. Hệ Alpine hiện tại vẫn là bản đang chạy và
phải giữ nguyên cho tới khi bản native qua nghiệm thu.

## Quy tắc bắt buộc

1. **Không thêm Alpine** vào nhánh native: không minirootfs, không `apk`/
   `apk-tools`, không Alpine repository, không BusyBox, không `ld-musl` lấy
   từ gói Alpine, không copy binary/thư viện từ APK vào initramfs native.
2. **libc:** dùng musl self-contained của Rust target
   `aarch64-unknown-linux-musl` hoặc musl upstream do dự án tự build cấu
   hình. Không lấy musl qua APK.
3. **Daemon ngoài (SSH, Wi-Fi, Bluetooth, ALSA...):** nếu kernel/userspace
   hiện chưa có bản Rust, phải build từ source upstream với musl/zig của
   mình, ghim version + sha256 + license, đóng gói độc lập và ghi
   `alpine_packages=none`. Nêu rõ lý do trong tài liệu.
4. **Binary C legacy** (shell VQGraphies, qeaf-run) chỉ được đóng gói nếu
   `readelf` cho thấy static, không interpreter; khai báo là bước chuyển
   tiếp trong manifest/CHANGELOG.
5. **Không sửa** kernel, DTB, firmware, phân vùng, boot image hay QEAF ABI
   nếu không thật cần. Không flash thiết bị nếu chưa có xác nhận rõ ràng.
6. **Test trước khi nói xong:** `cargo test --workspace --target
   x86_64-unknown-linux-gnu`, `bash tools/qeaf/check-headers.sh`,
   `bash native/tests/boot_rehearsal.sh`, và cross build
   `bash build/build_native_userspace.sh`. Ghi hash artifact thật.
7. **Không commit/push** trừ khi người dùng yêu cầu. Không tạo commit rỗng.
8. Khi một thành phần chưa thể thay thế an toàn: giữ nguyên và đánh dấu
   `LEGACY_DEPENDENCY` trong `docs/ALPINE_INDEPENDENCE_AUDIT.md`.

## Vị trí tài liệu

- `docs/ALPINE_INDEPENDENCE_AUDIT.md` - kiểm toán và trạng thái.
- `docs/NOVA_NATIVE_ARCHITECTURE.md` - kiến trúc, ranh giới.
- `docs/NOVA_INIT.md`, `docs/NOVA_SERVICE_MANAGER.md`,
  `docs/NOVA_PACKAGE_MANAGER.md` - từng thành phần.
- `docs/USB_DEBUGGING.md` - USB/RNDIS/ACM/SSH/console.
- `docs/NATIVE_BUILD_GUIDE.md` - build và verify.
- `CHANGELOG/YYYY-MM-DD.md` - bắt buộc cho thay đổi lớn.

## Ưu tiên

Bảo toàn khả năng boot hiện tại → không mất dữ liệu → tương thích phần cứng
violet → tương thích QEAF → loại bỏ Alpine → tối ưu.
