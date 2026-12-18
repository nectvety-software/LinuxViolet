# Màn hình khởi động NovaLinux (`nova-boot`)

Màn hình khởi động được vẽ sớm trong initramfs bởi `/usr/bin/nova-boot` trước
khi VQE shell chiếm DRM/KMS. Nó gồm:

- **Logo chữ lớn** `NovaLinux` dùng font **Ubuntu** (`Ubuntu.ttf`, Ubuntu Font
  Licence 1.0, nguồn `tools/bootui/fonts/Ubuntu.ttf`) với bóng đổ nhẹ và gạch
  nhấn màu cam Ubuntu (`#E95420`), phụ đề `Linux cho Redmi Note 7 Pro · violet`.
- **Ba khối trạng thái (logo + nhãn + trạng thái)** xếp ngang:
  - **Di động** — biểu tượng 4 vạch sóng, trạng thái `Đang dò` / `Sẵn sàng` /
    `Không có modem`.
  - **Wi-Fi** — biểu tượng sóng Wi-Fi 3 vòng cung + điểm, trạng thái
    `Đang kết nối` / `Đã kết nối` / `Không khả dụng`.
  - **Driver / Firmware** — biểu tượng chip IC, trạng thái `Đang nạp` /
    `Sẵn sàng` / `Thiếu firmware`.
  Màu trạng thái: cam `#E95420` (đang xử lý, icon nhấp nháy nhẹ), xanh
  `#3DDC84` (sẵn sàng), đỏ `#FF5A52` (thiếu/lỗi).
- **Log chữ nhỏ** (9.2 dp, nhỏ hơn nhiều so với logo 67 dp): 5 dòng gần nhất
  của nhật ký khởi động, dòng mới nhất sáng + chấm cam, các dòng cũ mờ dần;
  đường dẫn dài được rút gọn bằng `...`.
- Vòng xoay 12 chấm động và thanh tiến trình vô định phía dưới.

Toàn bộ bố cục thiết kế theo đơn vị dp trên khung 360 dp (tỉ lệ theo chiều
rộng màn hình), render trực tiếp framebuffer 32-bit XRGB8888 qua DRM/KMS dumb
buffer (fallback `/dev/fb0`), có hỗ trợ RGB565.

## Phối hợp với `/init`

`/init` (rootfs-overlay) làm theo giao thức tệp trong `/run`:

| Tệp | Ý nghĩa |
|---|---|
| `/run/boot-log` | Nhật ký khởi động, mỗi dòng một bước; `/init` ghi khi gắn filesystem, USB gadget/RNDIS, userdata `/opt`, preload app, nạp firmware modem/Bluetooth, ADSP, khởi động Wi-Fi, khởi động giao diện. Bản cuối được chép sang `/opt/state/boot.log` trước khi mở shell. |
| `/run/boot-st.mobile` | `loading` → `ok` khi gắn được phân vùng firmware modem; `warn` nếu thiếu modem. |
| `/run/boot-st.wifi` | `loading` → `ok` khi `wlan0` xuất hiện và được bật (hook trong `wifi-up.sh`); `warn` nếu driver không lên. |
| `/run/boot-st.fw` | `loading` → `ok` sau khi nạp modem/Bluetooth + khởi động ADSP; `warn` nếu thiếu firmware modem. |
| `/run/boot-ready` | `/init` tạo ngay trước khi chạy `/usr/bin/nova-shell`; `nova-boot` vẽ khung cuối, đợi 120 ms rồi thoát để nhả DRM master cho shell. `/init` có watchdog 3 s (`kill -9`) tránh treo boot. |

Luồng trong `/init`:

1. Sau khi mount `proc/sys/devtmpfs/devpts/tmp/run`, tạo các tệp trạng thái +
   log đầu tiên và chạy nền `/usr/bin/nova-boot` (log lỗi ở
   `/tmp/bootui.log`).
2. Các bước bring-up ghi thêm log/trạng thái; `nova-boot` đọc lại mỗi 50 ms,
   vẽ lại khi tệp đổi hoặc mỗi 80 ms cho animation.
3. Trước khi vào vòng lặp shell: `touch /run/boot-ready`, chờ `nova-boot`
   thoát, rồi mới chạy `/usr/bin/nova-shell`.

## Font và fallback tiếng Việt

- Logo và phần lớn chữ dùng `tools/bootui/fonts/Ubuntu.ttf` (Ubuntu variable
  font, cài vào `/usr/share/fonts/Ubuntu.ttf`; giấy phép tại
  `tools/bootui/fonts/Ubuntu-LICENSE.txt` → `/usr/share/doc/nova/font-Ubuntu-LICENSE.txt`).
- Bản Ubuntu hiện có không chứa đủ một số glyph tiếng Việt dựng sẵn (ví dụ
  `ộ`, `ẵ`, `ạ`, `ở`); `nova-boot` tự fallback **theo từng glyph** sang
  `Roboto.ttf` (đã có trong rootfs) khi `stb_truetype` không tìm thấy glyph
  trong Ubuntu. Nhờ vậy tiếng Việt hiển thị đầy đủ, logo vẫn thuần Ubuntu.

## Build, preview và kiểm thử

```sh
# Preview trên host (không cần DRM/điện thoại) → PNG 1080x2340
bash tools/bootui/preview.sh
# out/bootui/boot-loading.png  (Di động ok, Wi-Fi/firmware đang nạp)
# out/bootui/boot-ready.png    (cả 3 sẵn sàng)

# Chạy preview bằng binary aarch64 trên máy thật (không mở DRM):
nova-boot --font /usr/share/fonts/Ubuntu.ttf \
    --fallback-font /usr/share/fonts/Roboto.ttf \
    --log /run/boot-log --preview /tmp/boot.ppm \
    --preview-mobile ok --preview-wifi loading --preview-fw loading
```

- `build/make_rootfs.sh` biên dịch tĩnh `nova-boot.c` thành
  `/usr/bin/nova-boot`, chép `Ubuntu.ttf` + license và kiểm tra sự hiện diện
  của cả hai trong rootfs. Boot image (`build/build_boot.sh`) đóng gói initramfs
  chứa `/init`, `/usr/bin/nova-boot`, font và `wifi-up.sh`.
- Chỉ thấy màn hình khởi động sau khi flash boot image mới (rootfs là
  initramfs; thay tệp trên máy đang chạy không thay đổi `/init` của lần boot
  sau). Trên thiết bị, thời gian hiển thị phụ thuộc tốc độ bring-up (USB
  gadget `sleep 3`, firmware modem/Bluetooth, Wi-Fi, ADSP); màn hình thoát ngay
  khi shell chuẩn bị chạy.
- Giới hạn: chưa nhận cảm ứng (màn hình chỉ hiển thị), chưa xoay ngang (boot
  mặc định dọc 1080×2340), không tự vẽ lại nếu DRM/KMS không khả dụng
  (`nova-boot` thoát và `/init` tiếp tục bình thường).
