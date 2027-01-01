# Camera

NovaLinux có hai đường camera độc lập:

- **Camera trong máy (Qualcomm Spectra)** — userspace Linux native `camctl`
  nói trực tiếp với kernel `CAM_REQ_MGR` / `cam-sensor` / `cam-csiphy` /
  `cam-isp`, không cần HAL Android. Đã chạy được trên máy: probe cảm biến,
  cấp nguồn (MCLK/rail/reset), nạp bảng khởi tạo IMX586 4000×3000 10-bit,
  stream MIPI 4 lane, và pipeline CSID + VFE RDI0 lấy **frame RAW10 thật**
  (15.024.000 byte = 5008×3000) qua `camctl capture`, không lỗi MIPI RX —
  xem mục "Pipeline camera native (Qualcomm)".
- **Webcam USB UVC** — app `nova-camera` xem trước, chụp JPEG, quay AVI.

| Thành phần | Vai trò |
|---|---|
| `tools/camera/camctl.c` | Điều khiển camera native: liệt kê node, session, caps, mem, probe, bringup (sensor + CSIPHY) |
| `tools/camera/imx586_regs.h` | Bảng 275 thanh ghi mode 4000×3000 10-bit (sinh từ driver tham chiếu Intel IMX586) |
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
   `CAM_CONFIG_DEV` với `cam_csiphy_info` (lane_mask `0x1F` = clock lane 1 +
   4 data lane vật lý 0/2/3/4, settle `20`, 4 lane, data_rate
   `1.14 Gbps/lane`), rồi `CAM_START_DEV`. Kernel CSIPHY 2.0 bỏ qua
   `lane_assign` nên giá trị trường này không ảnh hưởng DPHY.
7. Teardown: `CAM_STOP_DEV` + `CAM_RELEASE_DEV` cho CSIPHY và sensor,
   `CAM_REQ_MGR_DESTROY_SESSION`.

Buffer lệnh cấp qua `CAM_REQ_MGR_ALLOC_BUF` với
`CMD_BUF_TYPE | KMD_ACCESS | UMD_ACCESS`, mmap để ghi `cam_packet`.

### Pipeline RDI đầy đủ: `camctl capture`

`capture` nối tiếp `bringup` với tầng ISP và **đã ra frame RAW10 thật trên
máy**:

1. Session mới trên `/dev/video0`.
2. CSIPHY slot 0: acquire + config (chưa start).
3. Sensor: probe (giữ fd), acquire, `INITIAL_CONFIG` bảng 4000×3000,
   `STREAMON` (chưa start).
4. `/dev/v4l-subdev1` (`cam-isp`): `CAM_QUERY_CAP` lấy
   `device_iommu.non_secure` và `cdm_iommu.non_secure`, `CAM_ACQUIRE_DEV`
   với `num_resources = CAM_API_COMPAT_CONSTANT` (chỉ tạo handle), rồi
   `CAM_ACQUIRE_HW` (`cam_acquire_hw_cmd_v1`, blob 152 B).
5. Buffer frame: `CAM_REQ_MGR_ALLOC_BUF` với
   `HW_READ_WRITE | UMD_ACCESS | PIXEL_BUF_TYPE`, map vào IOMMU ảnh của
   IFE; kích thước `align(w*10/8*h, 4K) + 4K`, stride =
   `align16(w*10/8)` (4000×3000 → 5008, khớp `ALIGNUP(stride,16)` của
   `cam_vfe_bus_update_wm`).
6. Sync fence trên `/dev/video1` (`CAM_SYNC_CREATE`). Node video được
   `scan_nodes()` quét cùng `v4l-subdevN` (trước đây `if subdev else video`
   bỏ sót toàn bộ `/dev/video*` → "no cam_sync node found").
7. Gói `CAM_ISP_PACKET_INIT_DEV_UMD` (op_code UMD = 0) **chỉ cấu hình**
   (`io_configs_offset = 0`, `num_io_configs = 0`, không mang fence/frame)
   qua `CAM_CONFIG_DEV`: buffer lệnh cấp thêm cờ
   `CAM_MEM_FLAG_HW_READ_WRITE` và map vào CDM IOMMU
   (`cdm_iommu.non_secure`), nếu không CDM không đọc được BL
   (`CAM-SMMU ion_fd:... not in the mapped list`).
8. `CAM_REQ_MGR_LINK` **chỉ gồm sensor + isp** (2 device). CSIPHY đặt
   `bridge_intf.ops.get_dev_info/link_setup = NULL` trong
   `cam_csiphy_dev.c` nên đưa vào link sẽ trả `-ENXIO`
   (`FATAL: dev ops NULL idx 1`).
9. `isp_send_update()`: gửi `CAM_REQ_MGR_SCHED_REQ` **trước**
   `CAM_CONFIG_DEV` với `CAM_ISP_PACKET_UPDATE_DEV_UMD` (op_code UMD = 1)
   mang 1 `cam_buf_io_cfg` (frame `mem_handle`, `fence`, `CAM_BUF_OUTPUT`,
   RAW10, stride 5008). Nếu gửi CONFIG trước SCHED,
   `cam_req_mgr_add_req()` trả `Add req failed: req id=1` / `-ENOENT`.
   Xếp UPDATE trước `CAM_START_DEV` để tránh bọt SOF đầu tiên.
10. Start theo thứ tự **ISP → CSIPHY → sensor** → log `isp started`,
    `csiphy started`, `sensor streaming, waiting for frame...`.
11. Chờ `CAM_SYNC_WAIT` (3 s). Khi RDI buf-done (`NOVA bus: wm irq evt=2
    idx=0 st1=0x1`), kernel `cam_sync_signal` fence; ghi
    `w*10/8*h` bytepacked RAW10 (15.024.000 B) ra file.

Blob acquire: header 24 byte (`version 0x1000`, `input_info_version
0x2000`), `cam_isp_in_port_info` 128 byte bắt đầu tại byte 24:
`res_type = PHY_0 (0x4001)`, DPHY 4 lane, `lane_cfg 0x3210` (xem lưu ý
CSID 1.7.0 bên dưới), `dt 0x2B`, format RAW10, `left_stop = w-1`,
`line_stop = h-1`, một out port `RDI_0 (0x3006)` cùng kích thước.

#### CSID 1.7.0 `CSI2_RX_CFG0` — 2 bit / bước 4 bit

Thử ghi `0xFFFFFFFF` vào `CSID_CSI2_RX_CFG0` đọc lại `all1 = 0x01333333`:
bits `[1:0]` là số lane−1, `[5:4] [9:8] [13:12] [17:16]` là chọn lane
DL0..DL3 dạng **2 bit**, `[21:20]` PHY select, bit `24` lane type. Kernel
tính `val = (lane_num−1) | (lane_cfg << 4) | ...`, nên `lane_cfg` là hoán
vị 4×2 bit (`0x3210` = đồng nhất DL0←0, DL1←1, DL2←2, DL3←3). Giá trị cũ
`0x4321` bị cắt thành phép xoay `{DL0←1,DL1←2,DL2←3,DL3←0}`, làm sai
toàn bộ header MIPI và gây `ECC` / `UNMAPPED_VC_DT` / `STREAM_UNDERFLOW`.
Với `0x3210` thì `rx_cfg0 = 0x32103`, không còn lỗi RX. Các giá trị
`CAM_VFE_RDI_BUS_DEFAULT_WIDTH/STRIDE = 0xFF01` là mặc định có chủ đích
cho RDI RAW, không phải nguyên nhân lỗi.

#### Biến môi trường chẩn đoán (`camctl capture`)

| Biến | Ý nghĩa |
|---|---|
| `NOVA_CAM_TP` | Sony MIPI CCS test pattern qua `0x0600`: `0` tắt, `1`/`3` nhiễu PN, `2`/`4` color bars. Dùng để kiểm chứng lane/byte alignment độc lập với ánh sáng/PLL |
| `NOVA_CAM_LANECFG` | Ghi đè `lane_cfg` (mặc định `0x3210`) |
| `NOVA_CAM_LANEMASK` | Ghi đè `lane_mask` CSIPHY (mặc định `0x1F`) |
| `NOVA_CAM_SETTLE` | Ghi đè settle count CSIPHY (mặc định `20`, đơn vị `200 MHz`) |
| `NOVA_CAM_EXP` / `NOVA_CAM_GAIN` | Ghi đè `0x0202/03` (exposure) và `0x0204/05` (analog gain) |

Teardown: stop sensor / ISP / CSIPHY, unlink, destroy sync obj, release
dev + buffer, destroy session. Mọi bước in trạng thái ra stdout để đọc
qua SSH/serial; lỗi giữa chừng vẫn dọn tài nguyên đã cấp.

Kết quả kiểm chứng trên máy (2026-12-31): `frame done`, `wrote 15024000
bytes`, `0` dòng `status RX`, `NOVA csid: rdi en … rx_cfg0=0x32103
lanes=4 lanecfg=0x3210`, `NOVA bus: wm irq evt=2 idx=0 st1=0x1`. Test
pattern `NOVA_CAM_TP=2` cho thấy color bars nguyên vẹn (chứng minh thứ tự
lane/settle/data rate đúng); chế độ thường cho ảnh RAW10 thật, giải mã
thành ảnh xem trước có cấu trúc cảnh rõ ràng. App `nova-camera` vẫn dùng
UVC cho tới khi tích hợp đường RAW này.

### Backend IMX586 trong `nova-camera` (`nova-isp.c`)

`nova-camera` có thêm backend cảm biến nội bộ: khi không tìm thấy webcam UVC
nào, app mở pipeline CAM (tái dùng toàn bộ core `camctl.c` qua
`#include "camctl.c"` trong `nova-isp.c`): session + sensor probe/config +
CSIPHY + VFE RDI0 4000×3000 RAW10, rồi debayer quad-bayer về RGB.

- **Preview**: 1000×750 (mỗi pixel = trung bình 2×2 quad cùng khối CFA),
  blit crop-to-fill như đường UVC; ~2 fps (mỗi frame = một chu kỳ
  bring-up + capture đầy đủ, đo ~0,53 s). CRM không bao giờ apply request
  per-frame cho pipeline userspace-only (traverse cứ bubble/skip, sáng
  dạng ISP delay=1), nên mỗi frame replay đúng chuỗi single-capture đã
  chứng minh — bỏ được bài toán per-frame fence.
- **Chụp ảnh**: bóp dừng phím shutter → một frame mới, debayer bilinear
  đầy đủ 2000×1500, lưu JPEG bằng `stbi_write_jpg` vào
  `/opt/state/DCIM/IMG_*.jpg`. Video chưa hỗ trợ (RAW10).
- **Debug qua SSH**: `touch /opt/state/debug/cam_snap` để chụp ảnh;
  `want_frame` xuất `frame.ppm` như các app khác.
- **Biến môi trường**: `NOVA_CAM_SLOT` (mặc định 1) + các biến
  `NOVA_CAM_*` của camctl; thêm `NOVA_ISP_CFA` (0=RGGB, 1=BGGR, 2=GRBG,
  3=GBRG — kiểm chứng màu khi chụp cảnh sáng), `NOVA_ISP_ROT`
  (0/90/180/270), `NOVA_ISP_GAIN8` (digital gain sau black level, mặc
  định 4 cho scene tối), `NOVA_ISP_BLACK` (mặc định 64).
- Kernel camera vẫn hoàn toàn stock — mọi logic nằm ở userspace.
- Lưu ý: ghi `0x0600` (test pattern) trong mode 4000×3000 này không cho
  pattern sạch như kỳ vọng (chỉ vài mức giá trị rời rạc) — không dùng
  làm chuẩn kiểm màu; kiểm màu bằng chụp cảnh sáng thật và đổi
  `NOVA_ISP_CFA`.

Build: `build/make_rootfs.sh` liên kết thêm
`tools/camera/nova-isp.c` vào `nova-camera`; test nhanh không cần flash:
push `out/nova-camera-new` qua SSH vào `/usr/bin/nova-camera` rồi chạy
lại app (rootfs là initramfs RAM, thay đổi mất khi reboot).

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
  native qua `camctl` (sensor + CSIPHY + CSID/VFE RDI0, ra frame RAW10 thật);
  app `nova-camera` vẫn chỉ dùng UVC cho tới khi tích hợp đường RAW này.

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

- App `nova-camera` ưu tiên webcam UVC; khi không có sẽ tự dùng backend
  IMX586 nội bộ (`nova-isp.c`, xem mục trên): preview RAW10 ~2 fps, chụp
  ảnh JPEG 2000×1500. Chưa có auto exposure (dùng `NOVA_ISP_GAIN8`), chưa
  quay video từ cảm biến nội bộ; màu CFA cần kiểm chứng với cảnh sáng
  (`NOVA_ISP_CFA`).
- Các bản debug kernel tạm (`NOVA` logs) đã gỡ sạch khỏi cây kernel WSL
  (bản phát hành dùng kernel proven từ recovery image, camera driver
  stock hoàn toàn).
- Video không có tiếng (không capture UVC audio).
- Không flash, không zoom số, không chỉnh phơi sáng; phụ thuộc khả năng
  của webcam.
- MJPEG full-size có thể > 8 MB/frame — buffer frame cap 8 MB.
