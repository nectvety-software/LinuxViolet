# Camera (nova-camera, UVC)

App camera của NovaLinux làm việc với **webcam USB UVC** trên `/dev/video*`:
xem trước trực tiếp, chụp ảnh JPEG, quay video AVI. Camera trong máy
(IMX586 phía sau, cảm biến trước) **không dùng được** trên NovaLinux — xem
mục "Giới hạn".

| Thành phần | Vai trò |
|---|---|
| `tools/camera/cam.c` `cam.h` | Core V4L2: quét thiết bị, chọn định dạng, streaming mmap, chụp still, ghi AVI |
| `tools/camera/main.c` | Giao diện nova-ui: preview, nút chụp/quay, chuyển camera |
| `tools/camera/vendor/` | `stb_image.h` (decode JPEG preview), `stb_image_write.h` (encode JPEG) |
| `tools/camera/test_avi.c` | Test host cho AVI writer, không cần camera |
| Launcher | Shortcut **Camera** trong dock chạy `/usr/bin/nova-camera` |

## Phần cứng và kernel

- Kernel cần `CONFIG_MEDIA_USB_SUPPORT=y` và `CONFIG_USB_VIDEO_CLASS=y`
  (đã có trong `kernel/novalinux.config`), cùng DWC3 dual-role + extcon để
  cổng USB-C chạy host mode khi cắm cáp OTG.
- Cắm webcam qua adapter USB-C OTG; kiểm tra bằng
  `ls /dev/video*` và `dmesg | grep -i uvc`.
- Camera nội bộ Qualcomm (CamX/Spectra) đã build trong kernel nhưng cần HAL
  Android userspace (`com.qti.sensor.imx586.so`…), không chạy trên musl
  initramfs, nên app chỉ hỗ trợ UVC.

## Luồng V4L2

1. `cam_scan()` đọc `/dev/video*` nhưng **chỉ mở node có driver
   `uvcvideo`** (đọc `/sys/class/video4linux/<node>/device/driver`). Mở các
   node khác rất đắt: vidc/Venus khởi động PIL firmware ngay trong `open()`
   và treo tiến trình ở trạng thái D khi initramfs không có firmware. Sau đó
   `VIDIOC_QUERYCAP` phải có `VIDEO_CAPTURE` + `STREAMING` và hỗ trợ
   MJPEG/YUYV; nếu một node mở được nhưng không stream, app thử node kế tiếp.
2. `cam_open()` ưu tiên **MJPEG** rồi **YUYV**; preview chọn size gần
   **1280×720** (fallback 640×480); FPS đọc qua `VIDIOC_G_PARM`.
3. `cam_start()`: `REQBUFS(4)` → mmap → `QBUF` → `STREAMON`;
   `cam_stop()` ngược lại (`STREAMOFF`, munmap, `REQBUFS(0)`).
4. `cam_frame(ms)` poll + `DQBUF`, copy frame vào buffer riêng rồi `QBUF`
   ngay; MJPEG được decode bằng stb_image cho preview, YUYV chuyển màu bằng
   số nguyên BT.601.

## Chụp ảnh

- Shutter dừng stream, đổi sang size lớn nhất (tới **4096×3072**) rồi chụp:
  - MJPEG: ghi thẳng bytes JPEG của camera (`FF D8 …`).
  - YUYV: decode → RGB → `stbi_write_jpg` quality 92.
- Sau đó khôi phục định dạng preview và stream lại (mở lại camera nếu
  driver không cho đổi định dạng khi đang chạy).
- Nếu chụp full-size lỗi, app lưu frame preview gần nhất.

## Quay video

- Định dạng nguồn giữ nguyên: MJPEG ghi AVI **MJPG 25 fps**, YUY2 ghi
  **YUY2 15 fps** (không transcode, không audio).
- `cam_record_frame()` bỏ frame thừa theo đồng hồ để khớp fps khai báo.
- Container AVI do app tự ghi (`avi_open/avi_frame/avi_close` trong
  `cam.c`): RIFF `AVI `, `hdrl` (`avih`, `strl` với `strh` `vids` và `strf`
  BITMAPINFOHEADER), `movi` (`00dc` + padding chẵn), cuối cùng là `idx1`;
  các trường size/total frames/stream length được vá khi đóng file.
  Đã kiểm tra metadata bằng Windows Media Foundation.

## Lưu trữ

Ảnh và video nằm trong **`/opt/state/DCIM`** (userdata ext4, còn sau reboot):

```
IMG_YYYYMMDD_HHMMSS.jpg
VID_YYYYMMDD_HHMMSS.avi
```

## Giao diện

- Thanh trên: nút Back, tiêu đề `Camera`, `"<w>x<h> <MJPG|YUYV> <fps>fps"`,
  đồng hồ `REC` khi đang quay.
- Đáy: nút chuyển camera (khi có ≥ 2 thiết bị), shutter tròn, nút quay.
- Preview fit theo tỉ lệ khung hình, scale nearest-neighbor vào framebuffer.
- Cử chỉ: Home/Back thoát app (đang quay thì file được đóng trước);
  Recents ghi `recents` vào `/opt/state/after_app` để launcher mở Recents.
- App cũng trả lời yêu cầu chụp màn hình của `tools/debug.py screen` qua
  `/opt/state/debug/want_frame` → `frame.ppm`, nên debug được UI camera qua
  SSH như launcher.
- Không có camera: hiện "No USB camera" kèm hướng dẫn cắm webcam; app quét
  lại mỗi giây. Rút cáp khi đang chạy: dừng quay, đóng file, báo
  "Camera disconnected" rồi quét lại.

## Build và kiểm chứng

```bash
bash tools/build-ui.sh          # -> out/ui/nova-camera (~860 KB static)
```

`build/make_rootfs.sh` build cùng cờ và cài vào `/usr/bin/nova-camera`;
rootfs check có tên file này trong danh sách bắt buộc.

Chẩn đoán thiết bị trên máy (không cần UI):

```sh
nova-camera --scan      # usb role + danh sách node UVC, định dạng, fps, frame đầu
```

Test AVI trên host (không cần webcam, dùng compiler của máy):

```bash
gcc -O1 -o /tmp/test_avi tools/camera/test_avi.c -lm && /tmp/test_avi /tmp
```

Lỗi thường gặp:

- Không thấy `/dev/video*`: cáp/adapter không OTG, hoặc DWC3 chưa vào host
  mode — xem `dmesg`.
- Preview đứng hoặc `Cannot allocate memory`: webcam không đủ băng thông
  MJPEG ở 720p; app tự hạ xuống 640×480, hoặc thử webcam/cáp khác.
- File AVI mở không được trên PC: kiểm tra đầu file có `RIFF`, `AVI ` và
  fourcc chunk `00dc`; dùng `test_avi` để so sánh.

## Giới hạn

- Chỉ UVC; không hỗ trợ camera trong máy (cần CamX HAL Android).
- Video không có tiếng (không capture UVC audio).
- Không flash, không zoom số, không chỉnh phơi sáng; phụ thuộc khả năng
  của webcam.
- MJPEG full-size có thể > 8 MB/frame — buffer frame cap 8 MB.
