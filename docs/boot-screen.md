# Màn hình khởi động NovaLinux (`nova-boot`)

Màn hình khởi động được vẽ sớm trong initramfs bởi `/usr/bin/nova-boot` trước
khi VQE shell chiếm DRM/KMS. Đây là **terminal nền đen** (font monospace
DejaVu Sans Mono, fallback Roboto cho tiếng Việt) hiển thị nhật ký bring-up
và kết quả kiểm tra tương thích driver/firmware:

- **Header terminal:** `nova@violet:~$ nova-boot --check-drivers`, đường kẻ
  mảnh màu xám tối.
- **Dòng log có màu theo mức độ:** `[ OK ]` xanh lá, `[WARN]` vàng,
  `[FAIL]` đỏ, `[DEF ]` xanh cyan (driver hoãn), `[INFO]` xám. Nội dung log
  lấy từ `/run/boot-log`; cửa sổ terminal tự cuộn để giữ các dòng mới nhất.
- **Footer trạng thái kết nối:** `kết nối modem OK · wifi LỖI · firmware OK`
  đọc từ `/run/boot-st.{mobile,wifi,fw}`, bên phải là `Đang khởi động...`
  hoặc `[ OK ] Hoàn tất` khi `/run/boot-ready` xuất hiện.
- **Hiệu ứng gõ chậm kiểu hacker:** mỗi dòng được gõ dần 24 ký tự mỗi 24 ms
  kèm con trỏ khối xanh ở cuối dòng, giữ 45 ms rồi mới sang dòng kế tiếp;
  không có spinner/thanh tiến trình vẽ lại liên tục, nền đen tuyệt đối.
  Khi `/run/boot-ready` xuất hiện, `nova-boot` vẫn gõ nốt các dòng còn hàng
  đợi rồi mới hiện `[ OK ] Hoàn tất` và thoát.

## Chống nhấp nháy (flicker)

Nguyên nhân bản cũ bị nhấp nháy: `nova-boot` dùng một DRM dumb buffer duy
nhất và mỗi vòng 80 ms lại `memcpy` nền toàn màn + vẽ lại toàn bộ khung hình
trong khi DRM đang quét buffer đó ra màn hình → tearing/nhấp nháy rõ rệt.

Bản mới dùng cơ chế giống `nova-ui` (shell/app):

1. Tạo **hai DRM dumb buffer** 32-bit XRGB8888, tô đen cả hai trước khi
   `SETCRTC` để không lộ khung trắng.
2. Mỗi lần log/trạng thái đổi, vẽ vào buffer sau (back), rồi gọi
   `DRM_IOCTL_MODE_PAGE_FLIP` (retry khi `EBUSY`) để đổi buffer nguyên tử.
3. Sau page flip, chờ `DRM_IOCTL_WAIT_VBLANK` mới vẽ khung kế tiếp vào buffer
   cũ (lúc này đã thành back), tránh ghi đè buffer đang scanout.
4. Nếu driver không hỗ trợ page flip, fallback copy sang buffer front +
   `DIRTYFB`; nếu chỉ có `/dev/fb0` thì dùng framebuffer trực tiếp.
5. Chỉ vẽ lại khi `/run/boot-log`, `/run/boot-st.*`, `/run/boot-ready` hoặc
   tiến độ gõ ký tự thay đổi (poll 20 ms), không còn vòng vẽ animation 80 ms;
   `clear_screen()` dùng `memset` đen để giữ nhịp gõ mượt.

## Kiểm tra kết nối và tương thích driver

`/init` chạy `/usr/bin/nova-drives hal` (census 27 feature của `drv-hal` đối
chiếu `/dev`, `/sys`, `/proc` thật) ngay trước khi mở giao diện, rồi ghi mỗi
feature thành một dòng terminal:

```text
[ OK ] screen READY drv-display::dsi+panel_nt36672a+wled
[WARN] gpu DEGRADED drv-gpu::a612
[WARN] wifi DEGRADED drv-wireless::wcn3990-wifi
[DEF ] infrared DEFERRED drv-ir::lpg-carrier
[INFO] Driver/firmware: 12 READY · 11 DEGRADED · 3 FAILED · 1 DEFERRED
```

- `READY`: driver/kernel phục vụ được; `DEGRADED`: có node nhưng thiếu đường
  userspace/calibration; `FAILED`: thiếu node/driver; `DEFERRED`: đã có
  protocol/model nhưng kernel chưa bind.
- Bản HAL đầy đủ (kèm evidence) được lưu ở `/run/boot-hal.txt` và chép sang
  `/opt/state/boot-hal.txt` để chẩn đoán sau boot.
- Các bước kết nối trong bring-up cũng dùng marker: USB RNDIS
  (`[ OK ] Kết nối USB rndis0 · 192.168.42.1` / `[WARN] Không thấy mạng USB`),
  modem/firmware (`[ OK ] Firmware modem sẵn sàng`), ADSP, Wi-Fi; `wifi-up.sh`
  cập nhật thêm dòng `[ OK ] wifi READY ...` hoặc `[FAIL] wifi FAILED ...`
  khi trạng thái `wlan0` được xác định.

### Kiểm tra firmware thật

`/init` cũng gọi `boot_firmware_check` để kiểm tra trực tiếp các ảnh firmware
có trên máy, không dùng danh sách giả:

```text
[ OK ] Khởi động CDSP (compute DSP)
[ OK ] CDSP sẵn sàng (8300000.qcom,turing)
[INFO] Kiểm tra firmware thật trên thiết bị
[ OK ] firmware adsp.mdt split image verified (28 segments)
[ OK ] firmware modem.mdt split image verified (28 segments)
[ OK ] firmware cdsp.mdt split image verified (9 segments)
[ OK ] firmware wlanmdsp.mbn elf32 machine=164
[ OK ] firmware bdwlan.bin bdwlan version=0x04040001
[ OK ] firmware tas2563_uCDSP.bin present (raw calibration 28871 bytes)
[ OK ] firmware qca bluetooth present (6 files)
[WARN] firmware a612_zap.mdt missing
[WARN] firmware a612_rgmu.bin missing
[WARN] firmware a630_sqe.fw missing
[WARN] firmware ipa_fws.mdt missing
[WARN] firmware CAMERA_ICP.elf missing
```

- `/init` symlink **mọi** file firmware trong `/modem/image` vào `/lib/firmware`
  nếu chưa có (không ghi đè file rootfs), nên có thêm `cdsp.mdt/bNN`, `venus`,
  `fpctzapp`, `goodixfp`...; sau đó ghi `1` vào `/sys/kernel/boot_cdsp/boot`
  để PIL nạp CDSP (dmesg: `8300000.qcom,turing: cdsp: Brought out of reset`).
- `adsp.mdt`/`modem.mdt`: `nova-drives fw verify` kiểm header ELF32 + đủ file
  `.bNN` cạnh `.mdt` đúng kích thước (28 segment).
- `cdsp.mdt`: `nova-drives fw verify` → 9 segment OK.
- `wlanmdsp.mbn`: `nova-drives fw inspect` nhận ELF32 machine 164.
- `bdwlan.bin`: nhận WCN3990 board-data, version `0x04040001`.
- `tas2563_uCDSP.bin`: calibration thô, kiểm tra hiện diện + kích thước thật.
- `qca`: đếm file `crbtfw*.tlv` + `crnv*.bin` thật trong `/lib/firmware/qca`
  (6 file trên violet).
- Các firmware manifest chỉ có trên phân vùng vendor (không mount được):
  `a612_zap.mdt`, `a612_rgmu.bin`, `a630_sqe.fw`, `ipa_fws.mdt`,
  `CAMERA_ICP.elf` được báo `[WARN] ... missing` thay vì bỏ qua.

## Phối hợp với `/init`

`/init` (rootfs-overlay) dùng giao thức tệp trong `/run`:

| Tệp | Ý nghĩa |
|---|---|
| `/run/boot-log` | Nhật ký khởi động, mỗi dòng một bước; có tiền tố `[ OK ]`/`[WARN]`/`[FAIL]`/`[DEF ]`/`[INFO]`. Bản cuối được chép sang `/opt/state/boot.log` trước khi mở shell. |
| `/run/boot-st.mobile` | `loading` → `ok` khi gắn được phân vùng firmware modem; `warn` nếu thiếu modem. |
| `/run/boot-st.wifi` | `loading` → `ok` khi `wlan0` xuất hiện và được bật (hook trong `wifi-up.sh`); `warn` nếu driver không lên. |
| `/run/boot-st.fw` | `loading` → `ok` sau khi nạp modem/Bluetooth + khởi động ADSP; `warn` nếu thiếu firmware modem. |
| `/run/boot-ready` | `/init` tạo sau khi đã ghi xong log driver/firmware; `nova-boot` gõ nốt các dòng còn hàng đợi, vẽ khung cuối `[ OK ] Hoàn tất`, đợi 250 ms rồi thoát để nhả DRM master cho shell. `/init` có watchdog 30 s (`kill -9`) tránh treo boot. |

Luồng trong `/init`:

1. Sau khi mount `proc/sys/devtmpfs/devpts/tmp/run`, tạo `/run/boot-log` và
   trạng thái ban đầu, chạy nền `/usr/bin/nova-boot` (log lỗi ở
   `/tmp/bootui.log`).
2. Các bước bring-up ghi thêm log có marker/trạng thái; `nova-boot` đọc lại
   mỗi 20 ms và gõ dần từng dòng theo nhịp chậm, chỉ vẽ khi nội dung đổi.
3. Trước khi vào vòng lặp shell: chạy `boot_driver_check` (`nova-drives hal`)
   và `boot_firmware_check` (`nova-drives fw verify/inspect` trên firmware
   thật, gồm CDSP vừa nạp), ghi dòng `[ OK ] Khởi động giao diện NovaLinux`, chép log/HAL sang
   `/opt/state/`, tạo `/run/boot-ready`, chờ `nova-boot` gõ hết hàng đợi và
   thoát, rồi mới chạy `/usr/bin/nova-shell`.
4. Shell chọn màn hình đầu tiên: nếu chưa có `oobe_done` → OOBE; nếu đã đặt
   **mật khẩu/Face ID** (`/opt/state/pin_sha256`) → màn hình khóa bảo mật
   (PIN/Face ID); nếu không có bảo mật → vào thẳng màn hình chính (Home).

## Font và fallback tiếng Việt

- Font terminal là `tools/bootui/fonts/DejaVuSansMono.ttf` (DejaVu Fonts,
  giấy phép Bitstream Vera/DejaVu; bản quyền tại
  `tools/bootui/fonts/DejaVu-LICENSE.txt` → `/usr/share/doc/nova/font-DejaVu-LICENSE.txt`),
  cài vào `/usr/share/fonts/DejaVuSansMono.ttf`.
- `DejaVuSansMono.ttf` monospace và có glyph tiếng Việt; `nova-boot` vẫn
  fallback **theo từng glyph** sang `Roboto.ttf` (`/usr/share/fonts/Roboto.ttf`)
  nếu thiếu glyph.

## Splash của bootloader (`splash`, `/dev/mmcblk0p73`)

Trước khi `/usr/bin/nova-boot` chạy, bootloader (ABL/LK) hiển thị ảnh splash từ
phân vùng `splash` (`p73`, 64 MiB) và kernel giữ lại qua Qualcomm continuous
splash (`_sde_kms_get_splash_data`) cho tới khi DRM userspace đổi khung hình.
Bản cũ chứa 4 frame **QeafdropOS** nền tối + gạch cyan (đây là màn hình chỉ có
vạch cyan thấy trước terminal).

- **Layout:** `0x0000..0x3fff` header `DDPH\x01` + zero; sau đó 4 frame BMP
  1080×2160 24-bit (6.998.454 B/frame) liên tiếp tại `0x4000`, `0x6b09b6`,
  `0xd5d36c`, `0x1409d22`; phần còn lại zero tới 64 MiB.
- **Ảnh mới:** `tools/bootui/make_splash.py` (cần Pillow, chạy bằng Windows
  Python trên host) vẽ 4 frame giống nhau: nền đen tuyệt đối, căn giữa logo lớn
  `NovaLinux Os` (Ubuntu Bold) và dòng dưới `Redmi Note 7 Pro - Violet`
  (Ubuntu Medium). Xuất `out/splash-novalinux.img` (sha256 `fe6a2fe9…`) và
  preview `out/bootui/splash-preview.png`.
- **Ghi / khôi phục:** backup bản cũ `out/splash-qeafdropOS-backup.img`
  (sha256 `713f4bcb…`); ghi bằng
  `dd if=out/splash-novalinux.img of=/dev/mmcblk0p73 bs=1M conv=fsync`
  (đã ghi trên máy, đọc lại khớp `fe6a2fe9…`, reboot `violet-linux` bình thường).
  Phân vùng `splash` độc lập với `boot`/`recovery` nên đổi ảnh không cần build
  lại boot image.

## Build, preview và kiểm thử

```sh
# Preview trên host (không cần DRM/điện thoại) → PNG 1080x2340
bash tools/bootui/preview.sh
# out/bootui/boot-loading.png  (terminal nền đen, log đang chạy)
# out/bootui/boot-ready.png    (đủ 27 dòng driver + footer [ OK ] Hoàn tất)

# Chạy preview bằng binary aarch64 trên máy thật (không mở DRM):
nova-boot --font /usr/share/fonts/DejaVuSansMono.ttf \
    --fallback-font /usr/share/fonts/Roboto.ttf \
    --log /run/boot-log --preview /tmp/boot.ppm \
    --preview-mobile ok --preview-wifi warn --preview-fw ok --preview-ready
```

- `build/make_rootfs.sh` biên dịch tĩnh `nova-boot.c` thành
  `/usr/bin/nova-boot`, chép `DejaVuSansMono.ttf` + license và kiểm tra sự
  hiện diện; Boot image (`build/build_boot.sh`) đóng gói initramfs chứa
  `/init`, `/usr/bin/nova-boot`, font, `nova-drives` và `wifi-up.sh`.
- Chỉ thấy màn hình khởi động mới sau khi flash boot image mới (rootfs là
  initramfs; thay tệp trên máy đang chạy không thay đổi `/init` của lần boot
  sau). Trên thiết bị, thời gian hiển thị phụ thuộc tốc độ bring-up (USB
  gadget `sleep 3`, firmware modem/Bluetooth, Wi-Fi, ADSP); màn hình thoát ngay
  khi shell chuẩn bị chạy.
- Giới hạn: chưa nhận cảm ứng (màn hình chỉ hiển thị), chưa xoay ngang (boot
  mặc định dọc 1080×2340), không tự vẽ lại nếu DRM/KMS không khả dụng
  (`nova-boot` thoát và `/init` tiếp tục bình thường).
