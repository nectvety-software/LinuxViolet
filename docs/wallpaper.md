# Hình nền và hình nền động (`nova-wallpaper`)

Ứng dụng hệ thống **Wallpaper** (`/usr/bin/nova-wallpaper`) cho phép chọn ảnh
hoặc video trong bộ nhớ và đặt làm:

1. **Hình nền** — ảnh tĩnh cho màn hình chính (`/opt/state/wallpaper.jpg`).
2. **Hình nền động** — khung động lặp cho màn hình chính
   (`/opt/state/wallpaper_live.pack`).
3. **Hình nền màn hình chờ** — ảnh tĩnh cho màn hình khoá
   (`/opt/state/lock_wallpaper.jpg`).
4. **Hình nền động màn hình chờ** — khung động lặp cho màn hình khoá
   (`/opt/state/lock_wallpaper_live.pack`).

Màn hình khoá dùng ảnh riêng nếu có; nếu chưa đặt gì cho màn hình khoá, shell
tự động dùng lại hình nền màn hình chính (kể cả bản động). Ảnh tĩnh và hình
nền động có thể cùng tồn tại: bản động được ưu tiên, bản tĩnh làm fallback.

## Nguồn media và giao diện

- Ứng dụng quét các thư mục: `/opt/storage` (sâu tối đa 3 cấp),
  `/opt/Pictures`, `/opt/Movies`, `/opt/wallpaper`, `/opt/wallpapers`,
  `/opt/state/DCIM`, `/opt/Download`, `/opt/Downloads`. Symlink thư mục bị bỏ
  qua để tránh trùng.
- Định dạng ảnh: JPG/JPEG, PNG, BMP, GIF (stb_image). Video: MP4, MKV, WEBM,
  MOV, M4V, AVI, 3GP, TS, M2TS, FLV (FFmpeg qua `nova-livewall`).
- Màn hình danh sách hiển thị thumbnail ảnh, loại tệp, dung lượng, đánh dấu
  "Đang dùng" và trạng thái hiện tại của màn hình chính / màn hình chờ.
- Chạm một tệp mở màn hình chi tiết: xem trước ảnh cover-crop, thông tin và
  4 lựa chọn cài đặt. Video hiển thị thẻ Video (khung hình sẽ được trích khi
  cài đặt).
- Ảnh động: khi chọn hình nền động, ứng dụng tự tạo gói NVLP hiệu ứng Ken
  Burns (zoom 1.0 → 1.10 → 1.0 + pan rất nhẹ, khép kín vòng lặp) tại 540×1170,
  8 fps, 48 khung (6 giây).
- Video:
  - Hình nền động: `/usr/bin/nova-livewall pack` giải mã video, lấy mẫu 48
    khung cover-crop 540×1170 RGB565, lặp vòng khi video ngắn hơn 6 giây.
  - Hình nền tĩnh: `/usr/bin/nova-livewall still` trích khung đầu thành BMP
    1080×2340.
- Khi cài đặt, tệp được ghi vào tệp tạm trong `/opt/state` rồi `rename()`
  nguyên tử; cài ảnh tĩnh sẽ xoá gói động tương ứng để bản tĩnh có hiệu lực.
- Metadata nguồn: `/opt/state/wallpaper_home.info` và
  `/opt/state/lock_wallpaper.info` (`mode=static|live`, `kind=image|video`,
  `source=<đường dẫn>`). Shell không phụ thuộc các tệp này.

## Định dạng gói NVLP v1

Gói là tệp nhị phân little-endian, shell `mmap()` đọc trực tiếp:

| Offset | Kích thước | Trường | Giá trị |
|---:|---:|---|---|
| 0 | 4 | magic | `"NVLP"` |
| 4 | 2 | version | `1` |
| 6 | 2 | header_size | `64` |
| 8 | 2 | width | 1..4096 (pack chuẩn: 540) |
| 10 | 2 | height | 1..4096 (pack chuẩn: 1170) |
| 12 | 2 | fps | 1..60 (pack chuẩn: 8) |
| 14 | 2 | flags | `0` (dự phòng) |
| 16 | 4 | frame_count | 1..20000 (pack chuẩn: 48) |
| 20 | 4 | frame_bytes | `width * height * 2` |
| 24 | 40 | reserved | 0 |

Theo sau header là `frame_count` khung liên tiếp, mỗi khung
`width × height` pixel **RGB565 little-endian** (byte thấp trước), không nén,
không có alpha. Shell kiểm tra kích thước tệp tối thiểu
`64 + frame_count * frame_bytes`.

## Kiến trúc shell

- `tools/shell/shell_core.c`:
  - Slot 0 = màn hình chính, slot 1 = màn hình chờ. Thứ tự ưu tiên mỗi slot:
    gói động → ảnh tĩnh; slot 1 không có gì thì fallback sang slot 0.
  - Gói động được `mmap` và chuyển RGB565 → ARGB vào 2 buffer luân phiên theo
    thời gian monotonic (`CLOCK_MONOTONIC`), tránh cấp phát lại mỗi khung.
  - Ảnh tĩnh giải mã bằng `stb_image` (đã bỏ `STBI_ONLY_JPEG` để nhận cả
    JPEG/PNG/BMP/GIF; tên tệp `.jpg` chỉ là quy ước, nội dung được nhận theo
    magic).
  - `shell_wallpaper()` ghép sẵn ảnh cover-crop + tint theme + dải status vào
    cache `wall_fit` theo kích thước màn/theme; buffer được tái sử dụng khi
    cùng kích thước.
  - `shell_wallpaper_reload()` xoá cache, đóng `mmap`, tăng generation để mọi
    cache phía trên (cover, home background, dim) dựng lại; được gọi sau khi
    ứng dụng trả quyền về shell, khi đổi theme và khi đổi vòng lặp ảnh nền cũ.
  - `shell_livewall_active()` / `shell_livewall_tick()` cho vòng lặp chính
    biết có cần vẽ lại khung mới không.
- `tools/shell-vq/nova-shell-vq.c`: khi ở Home hoặc Lock và đang dùng gói
  động, mỗi vòng lặp chính gọi `shell_livewall_tick()`; nếu sang khung mới thì
  đặt `shell_dirty = 1` và `nv_wait()` rút xuống 40 ms (thay vì 120 ms). Khi
  tắt màn hình hoặc đang mở Control Center/app khác, animation dừng và không
  tốn CPU vẽ.
- `tools/shell-vq/screens_system.c`: `vq_wall_cover()` cache theo generation
  của shell để không dùng lại khung cũ khi buffer luân phiên; nếu ảnh đã đúng
  kích thước màn (trường hợp Home/Lock) thì trả trực tiếp buffer fit, bỏ bước
  copy cover trung gian.
- `tools/shell-vq/screens_home.c`: `home_bg_image()` cache theo generation,
  nên icon plates được ghép lại trên từng khung động đúng trang/chủ đề.

## Widget Hình nền trên trang chính & đồng bộ Wallpaper

- **Widget Hình nền:** bật trong *Nhấn giữ trang chính → Tiện ích → Hình nền*
  (lưu `/opt/state/home_w_wallpaper`, mặc định tắt). Widget là thẻ 118 dp ở đầu
  trang 1, hiển thị ảnh xem trước cover-crop của hình nền home đang dùng
  (kể cả từng khung của hình nền động), loại đang dùng (`Ảnh tĩnh`,
  `Ảnh động`, `Video động`, `Video tĩnh`, `Mặc định`) và tên tệp nguồn đọc từ
  `/opt/state/wallpaper_home.info`. Chạm widget mở ứng dụng
  `/usr/bin/nova-wallpaper`; chạm nút "Sửa hình nền" trong menu nhấn giữ trang
  chính cũng mở ứng dụng này (đã bỏ vòng lặp cũ chỉ chép `/opt/wallpapers/*.jpg`
  vào `/opt/state/wallpaper.jpg` để tránh lệch metadata và gói động).
- **Đồng bộ hai chiều:** ứng dụng Wallpaper vẫn là nguồn sự thật duy nhất
  (`/opt/state/wallpaper_home.info` + `wallpaper.jpg` / `wallpaper_live.pack`).
  Khi ứng dụng trả quyền về shell, `shell_wallpaper_reload()` và
  `home_bg_invalidate()` làm mới nền Home/Lock; đồng thời `vq_wallpaper_poll()`
  (gọi trong vòng lặp chính khi ở Home/Lock, kiểm tra inode/mtime/size tối đa
  mỗi 500 ms) phát hiện thay đổi từ ứng dụng hoặc CLI và reload cache. Cache
  xem trước của widget khóa theo `shell_wallpaper_generation()` + con trỏ
  nguồn nên tự cập nhật khi ảnh tĩnh đổi hoặc khi khung hình nền động chạy.
  Metadata widget đọc lại mỗi lần dựng trang nên trạng thái "Đang dùng" trong
  Wallpaper app và widget luôn khớp nhau.
- **Kiểm thử host:** `SHELL_SCREEN=home SHELL_WALL_TEST=1 /tmp/shell-host/nova-shell`
  kiểm tra bật/tắt widget ghi file, model Home tính widget, tap/action
  `A_WALLPAPER_EDIT` đặt `pending_launch` tới app `wallpaper`, và
  `vq_wallpaper_poll()` phát hiện đổi metadata + tăng generation →
  **`WALLPAPER_WIDGET_TEST_PASS fails=0`**. Preview bằng cách đặt
  `/opt/state/home_w_wallpaper=1` và chạy `tools/shell/preview.sh`; màn chọn
  tiện ích: `SHELL_SCREEN=widgets`.

## Công cụ và CLI

`/usr/bin/nova-livewall` là wrapper shell đặt `LD_LIBRARY_PATH` tới FFmpeg
trong `/opt/ffmpeg/lib` rồi chạy `/usr/bin/nova-livewall-bin` (Rust musl
dynamic, dùng crate `nova-media`, cùng mô hình với `nova-video`).

```sh
nova-livewall pack  <video> <out.pack> [width height fps frames]
nova-livewall still <video> <out.bmp>  [width height at_ms]
```

Mặc định: `540 1170 8 48` cho pack; `1080 2340 0` cho still.

`nova-wallpaper` cũng có chế độ dòng lệnh không cần màn hình:

```sh
nova-wallpaper --list
nova-wallpaper --apply <file> <home|live|lock|lock-live>
```

`--list` in `<image|video>\t<path>`; `--apply` in `APPLY-OK <mode> <path>`
hoặc lỗi `APPLY-ERROR ...` (mã thoát 1). Đây là đường test/ tự động hoá hữu
ích khi chưa thao tác UI.

## Kiểm thử đã chạy trên thiết bị (2026-12-17)

- `nova-livewall` trên máy thật với video MP4 9 MB trong `/opt/storage/Videos`:
  - `still` 720×1560 (bản đầu) mất 1 s, tạo BMP 3.369.654 byte.
  - `pack` 540×1170, 8 fps, 48 khung mất 15 s, tạo gói 60.652.864 byte; header
    đọc được `4e 56 4c 50 01 00 40 00 1c 02 92 04 08 00 00 00 30 00 00 00 f0 47 13 00`.
- CLI `--apply` đã chạy đủ: ảnh tĩnh home, ảnh động home (1 s), ảnh tĩnh lock,
  video tĩnh home (trích BMP, tự xoá gói động cũ), video động home.
- UI thật (điều khiển bằng `appcmd` + `vtouch` + shell debug):
  - Mở app từ icon Home; chụp màn hình danh sách, chi tiết ảnh, chi tiết
    video, màn hình đang xử lý và "Đã áp dụng".
  - Cài hình nền động từ ảnh (Home + Lock), cài hình nền tĩnh từ video (Lock,
    tự xoá `lock_wallpaper_live.pack`), cài hình nền động từ video (Home, mất
    ~19 s với spinner, gói 60.652.864 byte).
  - Chụp 2 khung Home/Lock cách nhau 1 s khi đang dùng gói động: MD5 khác
    nhau và ảnh khác nhau (animation chạy); khung tĩnh giống hệt nhau.
  - Cử chỉ: vuốt cạnh trái (Back) từ chi tiết về danh sách rồi thoát app;
    vuốt đáy lên (Home) làm app `SIGSTOP` (trạng thái `T`), shell về Home,
    mở lại app từ icon tiếp tục đúng màn hình chi tiết với cùng PID.
- Đo CPU shell khi Home dùng gói động 8 fps: 571 tick / 10 s (~57% một nhân)
  sau khi tối ưu tái sử dụng buffer fit và bỏ copy cover trung gian.

## Giới hạn đã biết

- Gói động không có âm thanh; video động lấy mẫu 8 fps (không phải phát đủ
  fps gốc), tối đa 48 khung/6 giây mỗi vòng.
- Video dài được lấy mẫu theo thời gian thực từ đầu video và lặp vòng; không
  có UI chọn đoạn bắt đầu/kết thúc.
- Ảnh không xử lý EXIF rotation (stb_image); ảnh GIF chỉ lấy khung đầu (hiệu
  ứng động do Ken Burns tạo).
- Font Roboto trên máy không có glyph CJK nên tên tệp chứa chữ Hán/Trung
  Quốc hiển thị dấu `?` trong UI (tệp vẫn được xử lý bình thường).
- Tạo gói video 48 khung mất khoảng 15–19 s trên Snapdragon 675; UI hiển thị
  màn hình chờ có chấm động nhưng không có thanh tiến độ phần trăm.
- Chưa kiểm thử xoay ngang khi app Wallpaper đang mở (layout có scroll dự
  phòng theo chiều cao màn hình).
