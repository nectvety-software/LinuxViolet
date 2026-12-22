# Camera

NovaLinux có hai đường camera độc lập:

- **Camera trong máy (Qualcomm Spectra)** — userspace Linux native `camctl`
  nói trực tiếp với kernel `CAM_REQ_MGR` / `cam-sensor` / `cam-csiphy` /
  `cam-isp`, không cần HAL Android. Hiện đã: probe cảm biến, cấp nguồn
  (MCLK/rail/reset), nạp bảng khởi tạo IMX586 4000×3000 10-bit, stream MIPI
  (sensor + CSIPHY), và pipeline CSID + VFE RDI0 lấy một frame RAW10 qua
  `camctl capture` (chưa kiểm chứng trên máy) — xem mục
  "Pipeline camera native (Qualcomm)".
- **Webcam USB UVC** — app `nova-camera` xem trước, chụp JPEG, quay AVI.

| Thành phần | Vai trò |
|---|---|
| `tools/camera/camctl.c` | Điều khiển camera native: liệt kê node, session, caps, mem, probe, bringup (sensor + CSIPHY) |
| `tools/camera/imx586_regs.h` | Bảng 258 thanh ghi mode 4000×3000 10-bit (sinh từ driver tham chiếu Intel IMX586) |
| `tools/camera/cam.c` `cam.h` | Core V4L2 UVC: quét thiết bị, chọn định dạng, streaming mmap, chụp still, ghi AVI |
| `tools/camera/main.c` | Giao diện nova-ui: preview, nút chụp/quay, chuyển camera |
| `tools/camera/vendor/` | `stb_image.h` (decode JPEG preview), `stb_image_write.h` (encode JPEG) |
| `tools/camera/test_avi.c` | Test host cho AVI writer, không cần camera |
| Launcher | Shortcut **Camera** trong dock chạy `/usr/bin/nova-camera` |

## Pipeline camera native (Qualcomm)

### Bản đồ node (violet)

| Node | Tên sysfs | Vai trò |
|---|---|---|
| `/dev/video0` | `cam-req-mgr` | Session, cấp phát buffer lệnh (mem mgr) |
| `/dev/video1` | `cam_sync` | Fence đồng bộ |
| `/dev/v4l-subdev1` | `cam-isp` | CSID + ISPIF + VFE |
| `/dev/v4l-subdev2..4` | `cam-csiphy-driver` | CSIPHY 0/1/2 |
| `/dev/v4l-subdev9..15` | `cam-sensor-driver` | Slot cảm biến 0..6 |
| `/dev/v4l-subdev5..8` | `cam-actuator-driver` | Actuator |
| `/dev/v4l-subdev16..19` | `cam-flash-dev` | Flash |
| `/dev/v4l-subdev20..23` | `cam-eeprom` | EEPROM |
| `/dev/v4l-subdev24/25/26` | `cam-icp`/`cam-jpeg`/`cam-lrme` | ICP, JPEG, LRME |

Slot violet: **1 = IMX586** (camera chính), 0 = S5K5E8, 2 = OV13855.
IMX586 dùng `camera_id=1`, CCI slave 8-bit `0x34`, chip id `0x0016=0x0586`,
CSIPHY 0 (4 lane), MCLK 24 MHz, rail `cam_vio 1.8V / cam_vana 2.9V / cam_vaf 2.8V`.

### `camctl`

```sh
camctl nodes                 # liệt kê /dev/video* và /dev/v4l-subdev* + driver
camctl caps                  # CAM_QUERY_CAP từng cam-sensor-driver
camctl mem                   # cấp phát + mmap thử buffer lệnh
camctl probe 1 imx586        # power-up tạm + đọc chip id (tự đóng fd -> tắt nguồn)
camctl bringup 1 imx586      # probe + acquire + init + stream-on + CSIPHY
camctl capture 1 /opt/state/cap.raw [w] [h]
                             # pipeline đầy đủ sensor -> CSIPHY -> CSID ->
                             # VFE RDI0, chờ fence một frame rồi ghi RAW10
```

`bringup` giữ **cùng một fd** cho probe/acquire/config/start vì
`cam_sensor_shutdown()` chạy mỗi lần đóng subdev và sẽ reset trạng thái.
Không mở/đóng lại node cảm biến khi đang stream (kể cả để query caps).

### Chuỗi ioctl đã kiểm chứng

1. `CAM_REQ_MGR_CREATE_SESSION` trên `/dev/video0`.
2. `CAM_ACQUIRE_DEV` trên sensor subdev → kernel cấp nguồn (MCLK, rail,
   RESET/STANDBY, CUSTOM_GPIO) và trả `device_handle`.
3. `CAM_CONFIG_DEV` gói `cam_packet`, header `op_code =
   CAM_SENSOR_PACKET_OPCODE_SENSOR_INITIAL_CONFIG`, cmd buffer chứa
   `cam_cmd_i2c_info` + random-write 258 thanh ghi (`addr_type=WORD`,
   `data_type=BYTE`).
4. `CAM_CONFIG_DEV` gói `op_code = STREAMON` chứa `0x0100 = 0x01`.
5. `CAM_START_DEV` → kernel áp stream-on; log `CAM_START_DEV Success`.
6. CSIPHY: `CAM_ACQUIRE_DEV` (`info_handle` → `cam_csiphy_acquire_dev_info`),
   `CAM_CONFIG_DEV` với `cam_csiphy_info` (lane_mask `0x1F`, lane_assign
   `0x4321`, 4 lane, data_rate `1.12 Gbps/lane`), rồi `CAM_START_DEV`.
7. Teardown: `CAM_STOP_DEV` + `CAM_RELEASE_DEV` cho CSIPHY và sensor,
   `CAM_REQ_MGR_DESTROY_SESSION`.

Buffer lệnh cấp qua `CAM_REQ_MGR_ALLOC_BUF` với
`CMD_BUF_TYPE | KMD_ACCESS | UMD_ACCESS`, mmap để ghi `cam_packet`.

### Pipeline RDI đầy đủ: `camctl capture`

`capture` nối tiếp `bringup` với tầng ISP và trả về một frame thật:

1. Session mới trên `/dev/video0`.
2. CSIPHY slot 0: acquire + config (chưa start).
3. Sensor: probe (giữ fd), acquire, `INITIAL_CONFIG` bảng 4000×3000,
   `STREAMON` (chưa start).
4. `/dev/v4l-subdev1` (`cam-isp`): `CAM_QUERY_CAP` lấy
   `device_iommu.non_secure`, `CAM_ACQUIRE_DEV` với `num_resources =
   CAM_API_COMPAT_CONSTANT` (chỉ tạo handle), rồi `CAM_ACQUIRE_HW`
   (`cam_acquire_hw_cmd_v1`, blob 152 B).
5. Buffer frame: `CAM_REQ_MGR_ALLOC_BUF` với
   `HW_READ_WRITE | UMD_ACCESS | PIXEL_BUF_TYPE`, map vào IOMMU ảnh của
   IFE; kích thước `align(w*10/8*h, 4K) + 4K`, stride = `w*10/8`.
6. Sync fence trên `/dev/video1` (`CAM_SYNC_CREATE`).
7. Gói `CAM_ISP_PACKET_INIT_DEV` (op_code UMD = 0) qua
   `CAM_CONFIG_DEV`: chỉ có 1 KMD command buffer (length 0) và 1 io config
   RDI0 trỏ buffer frame, format MIPI RAW10, plane stride `w*10/8`,
   `fence` = sync obj vừa tạo.
8. `CAM_REQ_MGR_LINK` (sensor + csiphy + isp) → ISP chuyển ACQUIRED →
   READY; sau đó start theo thứ tự **ISP → CSIPHY → sensor**.
9. Chờ `CAM_SYNC_WAIT` (3 s). Khi RDI buf-done, kernel
   `cam_sync_signal` fence; ghi `w*10/8*h` byte packed RAW10 ra file.

Blob acquire: header 24 byte (`version 0x1000`, `input_info_version
0x2000`), `cam_isp_in_port_info` 128 byte bắt đầu tại byte 24:
`res_type = PHY_0 (0x4001)`, DPHY 4 lane, `lane_cfg 0x4321`, `dt 0x2B`,
format RAW10, `left_stop = w-1`, `line_stop = h-1`, một out port
`RDI_0 (0x3006)` cùng kích thước.

Teardown: stop sensor / ISP / CSIPHY, unlink, destroy sync obj, release
dev + buffer, destroy session. Mọi bước in trạng thái ra stdout để đọc
qua SSH/serial; lỗi giữa chừng vẫn dọn tài nguyên đã cấp.

**Đã chạy trên máy (2026-12-22)**, kết quả từng chặng:

| Chặng | Kết quả trên violet |
|---|---|
| `camctl probe 1 imx586` | OK — `sensor_id:0x586`, slave `0x34` |
| sensor `ACQUIRE_DEV` + init + streamon | OK (`CAM_START_DEV Success`) |
| CSIPHY acquire + config | OK (4 lane, 1.14 Gbps/lane) |
| ISP `ACQUIRE_DEV` + `ACQUIRE_HW` | OK — IFE 1.7.0, `Acquire HW successful` |
| `CAM_REQ_MGR_LINK` sensor + csiphy + isp | **ENXIO** — xem dưới |
| `CAM_REQ_MGR_LINK` sensor + isp | OK |
| ISP/CSIPHY/sensor `START_DEV` | OK |
| Fence RDI0 | chưa có frame (timeout 3 s) |

- **Link phải là sensor + ISP.** Kernel tạo handle CSIPHY với
  `bridge_params.ops = NULL` (`cam_csiphy_core.c:772`), nên
  `cam_get_device_ops()` trả NULL và `cam_req_mgr` từ chối link bằng ENXIO
  (`__cam_req_mgr_setup_link_info: FATAL: device ops NULL`). CSIPHY vẫn được
  acquire/config/start qua fd riêng. `camctl capture` mặc định giờ link 2 thiết
  bị; `CAMCTL_CSIPHY_LINK=1` để thử lại kiểu 3 thiết bị trên kernel khác.
- **Đã giải mã đúng `status RX` (2026-12-22).** 8 bit thấp là bit *thông tin*
  chứ không phải lỗi: `CSID_CSI2_RX_INFO_PHY_DL0..DL3_{SOT,EOT}_CAPTURED`
  (`cam_ife_csid_core.h:26-33`). `0xd000ff`/`0xc000ff` = **cả 4 lane đều bắt
  được SOT và EOT** ⇒ PHY, lane mapping và tốc độ bit đã đúng, dữ liệu CSI-2
  thực sự tới IFE. Các bit lỗi thật chỉ còn `BIT(22) UNMAPPED_VC_DT`
  (+ `BIT(23) STREAM_UNDERFLOW`, thỉnh thoảng `BIT(20) ECC`). Đã kiểm chứng
  thêm: bật test pattern của cảm biến (`0x0601=0x02`, `CAMCTL_TESTPAT=1`),
  quét lại VC 0–3 × DT {0x2B,0x2A,0x2C,0x2D,0x2E,0x2F,0x30,0x12} sau khi link
  đã là sensor+ISP, và quét data rate 1,5–2,4 Gbps/lane — tất cả vẫn timeout
  với **cùng một dấu lỗi**, nên không phải sai VC/DT/rate hay bảng mode cảm
  biến.
- **Nguyên nhân thật: gói ISP INIT của `camctl` không mang cấu hình phần
  cứng.** `isp_send_init()` gửi `CAM_ISP_PACKET_INIT_DEV` với *một* cmd buf
  `length = 0` (chỉ có io config). Ở KMD,
  `cam_ife_mgr_config_hw()` (`cam_ife_hw_mgr.c:2497`) lập trình qua CDM theo
  `cfg->num_hw_update_entries`; không có entry nào thì nó chỉ đi tới nhánh
  `CAM_ERR(CAM_ISP, "No commands to config")` — tức CSID (path/RDI, TG/SOF)
  và VFE (module, WM, bus) **không được lập trình**. Hệ quả khớp với mọi quan
  sát: CSID chạy (thấy SOT/EOT), không có RDI path ⇒ `UNMAPPED_VC_DT` +
  `STREAM_UNDERFLOW`, không có SOF ⇒ fence RDI0 không bao giờ signal.
- **Kernel trên máy bật được debug runtime.** `/sys/module/cam_debug_util/parameters/debug_mdl`
  đặt được bitmask module (`CAM_CDM`=1, `CAM_ISP`=8, `CAM_CRM`=16,
  `CAM_UTIL`=1<<17, `CAM_REQ`=1<<24) nên đọc được trace `CAM_DBG` của ISP.
  Trace cho thấy CSID **có** được lập trình RDI (thấy
  `cam_ife_csid_disable_rdi_path: CSID:2 res_id:0` lúc teardown) và CSID irq
  bắn liên tục với `status RX` có `BIT(20) ECC`; nhưng **không** thấy dòng
  `process cmd buffer for device` của `cam_ife_mgr_prepare_hw_update`, tức
  packet của `camctl` chưa đi qua bước prepare ⇒ mọi cmd buffer/blob đều
  không tới phần cứng.
- Đã bổ sung đóng gói **generic blob** (`CAMCTL_ISP_BLOBS=1`): clock config
  (usage RDI, `rdi_hz`), CSID clock và BW vote — kernel nhận packet (không còn
  `EFAULT`), nhưng do prepare chưa chạy nên blob vẫn chưa được áp.
- Cùng gốc rễ đó, đường request-based cũng chưa hoàn chỉnh: gửi thêm một gói
  `UPDATE_DEV` (op 0x1) sau `START_DEV` chỉ chạy được khi đã gọi
  `CAM_REQ_MGR_SCHED_REQ` trước (nếu không: `cam_req_mgr_cb_add_req: req 1
  not found in in_q`). `camctl` giờ có `CAMCTL_ISP_UPDATE=1` để thử nhánh
  này; bước còn thiếu là **sinh các blob cấu hình CSID/VFE cho IFE 1.7.0**
  đưa vào cmd buf của gói INIT (tương đương phần CamX làm trong userspace).
- Ghi chú công cụ: nhánh Xiaomi OSS `violet-p-oss`/`violet-q-oss` (và cả
  `cepheus-q-oss`, `android_kernel_oneplus_sm8150`) **không** publish
  `techpack/camera`; `git ls-tree | grep -ci imx586` = 0. Bảng mode phải lấy
  từ blob vendor hoặc từ phân vùng Android trên máy
  (`/proc/partitions` có `mmcblk0p1..p87`, kernel chạy có ext4).
- Log kernel trên máy nằm ở `/opt/state/kmsg.log` (không có `dmesg`/`cat` trong
  userspace tối giản; đọc bằng `while IFS= read -r l; do echo "$l"; done <
  /opt/state/kmsg.log`).

## Real Face ID provider (`--faceid`)

`nova-camera` có chế độ headless `--faceid` (wrapper `/usr/bin/nova-faceid`)
được shell dùng khi driver camera sẵn sàng:

```sh
nova-faceid status                     # READY backend=uvc device=/dev/video0 | READY backend=internal | UNAVAILABLE
nova-faceid enroll --out template.bin  # 3 khung, face detect + liveness -> NOVAFACE template
nova-faceid verify --template template.bin [--alt alt.bin]
nova-faceid selftest                   # FACEID_SELFTEST_PASS (không cần camera)
```

Backend UVC dùng `cam.c` (V4L2 MJPEG/YUYV); backend nội bộ dùng lệnh ghi ảnh
trong `/opt/state/faceid_capture_cmd` (env `NOVA_FACEID_CAPTURE_CMD`) nhận
`NOVA_FACEID_FRAME` khi camera trước đã có driver capture. Pipeline/template
nằm ở `tools/faceid/`; chi tiết state/UI/giới hạn xem `docs/face-id.md`.

## Phần cứng và kernel

- Kernel cần `CONFIG_MEDIA_USB_SUPPORT=y` và `CONFIG_USB_VIDEO_CLASS=y`
  (đã có trong `kernel/novalinux.config`), cùng DWC3 dual-role + extcon để
  cổng USB-C chạy host mode khi cắm cáp OTG.
- Cắm webcam qua adapter USB-C OTG; kiểm tra bằng
  `ls /dev/video*` và `dmesg | grep -i uvc`.
- Camera nội bộ Qualcomm (CamX/Spectra) chạy được ở mức kernel + userspace
  native qua `camctl` (sensor + CSIPHY); app `nova-camera` vẫn chỉ dùng UVC
  cho tới khi tầng CSID/VFE hoàn tất.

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

- App `nova-camera` chỉ dùng UVC; camera trong máy dùng `camctl capture`
  (pipeline CSID/VFE RDI0, chưa kiểm chứng trên máy) trước khi tích hợp
  được frame RAW vào app.
- Video không có tiếng (không capture UVC audio).
- Không flash, không zoom số, không chỉnh phơi sáng; phụ thuộc khả năng
  của webcam.
- MJPEG full-size có thể > 8 MB/frame — buffer frame cap 8 MB.
