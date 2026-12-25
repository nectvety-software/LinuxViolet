# Camera

NovaLinux có hai đường camera độc lập:

- **Camera trong máy (Qualcomm Spectra)** — userspace Linux native `camctl`
  nói trực tiếp với kernel `CAM_REQ_MGR` / `cam-sensor` / `cam-csiphy` /
  `cam-isp`, không cần HAL Android. Đã đo trên máy: probe cảm biến (slot 1 =
  IMX586, chip id `0x0586`), cấp nguồn (MCLK/rail/reset), nạp bảng khởi tạo
  IMX586 4000×3000 10-bit, stream MIPI (sensor + CSIPHY) và link
  `CAM_REQ_MGR` sensor + ISP đều chạy. **Chưa có frame**: `camctl capture`
  dừng ở fence (`-110`) vì đường RDI0 chưa ghi buffer — xem mục
  "Pipeline camera native (Qualcomm)" và "Trạng thái đo trên máy".
- **Webcam USB UVC** — trên nhánh native app `novacam` (Rust) xem trước,
  chụp **JPEG** và quay **MP4**; app C `nova-camera` (legacy, đồng thời là
  provider `--faceid`) vẫn xem trước, chụp JPEG, quay AVI.

| Thành phần | Vai trò |
|---|---|
| `tools/camera/camctl.c` | Điều khiển camera native: liệt kê node, session, caps, mem, probe, bringup (sensor + CSIPHY) |
| `tools/camera/imx586_regs.h` | Bảng 258 thanh ghi mode 4000×3000 10-bit (sinh từ driver tham chiếu Intel IMX586) |
| `tools/camera/cam.c` `cam.h` | Core V4L2 UVC: quét thiết bị, chọn định dạng, streaming mmap, chụp still, ghi AVI |
| `tools/camera/main.c` | Giao diện nova-ui: preview, nút chụp/quay, chuyển camera |
| `native/crates/nova-ui/src/bin/novacam.rs` | App camera native (Rust): viewfinder DRM, chụp JPEG, quay MP4, chuyển camera, chế độ headless `--list/--photo/--record/--raw` |
| `native/crates/nova-ui/src/ffmpeg.rs` | Nạp FFmpeg 9 qua `dlopen` (`/usr/lib/ffmpeg` hoặc `/opt/ffmpeg/lib`): mã hoá MJPEG (ảnh), MPEG-4 Part 2 + muxer MP4, giải mã MJPEG cho preview |
| `native/crates/nova-ui/src/ffmpeg_sys.rs` | Struct/constant FFmpeg 9 (bindgen từ header của `tools/media-rs`, khớp ABI libavcodec 63/libavformat 63) |
| `tools/camera/vendor/` | `stb_image.h` (decode JPEG preview), `stb_image_write.h` (encode JPEG) |
| `tools/camera/test_avi.c` | Test host cho AVI writer, không cần camera |
| Launcher | Shortcut **Camera** trong dock chạy `/usr/bin/nova-camera` |

## Ứng dụng camera native (`novacam`)

`novacam` (Rust, `native/crates/nova-ui/src/bin/novacam.rs`) là app camera
được shell ưu tiên mở trên ảnh native (shell dùng `/usr/bin/novacam` nếu có,
không thì quay về `/usr/bin/nova-camera`). Nó chỉ nói chuyện với kernel qua
V4L2 nên dùng được với mọi node capture chuẩn (hiện là webcam UVC
`uvcvideo`).

- **Chọn thiết bị:** tự chọn node `uvcvideo` có `VIDEO_CAPTURE` (bỏ qua node
  điều khiển `cam-*` của Spectra vì pipeline trong máy do `camctl` điều
  khiển, không phải node stream V4L2). `--list` in toàn bộ `/dev/video*` kèm
  driver/caps và đánh dấu `uvc` / `internal(spectra)` / `other`, cùng trạng
  thái FFmpeg.
- **Xem trước:** khung YUYV/RGB565 đổi sang RGB24 tại chỗ; khung MJPEG được
  giải mã bằng FFmpeg (decoder `mjpeg`). Preview được scale giữ tỉ lệ (letterbox)
  vào vùng trên thanh điều khiển, vẽ lên DRM qua Nova UI.
- **Chụp ảnh:** chạm vòng tròn shutter. Khung MJPEG được ghi thẳng bytes JPEG
  của camera; khung YUYV được mã hoá JPEG (encoder `mjpeg`, YUVJ420P, q=2)
  bằng FFmpeg. Ảnh lưu vào `/opt/storage/Pictures/IMG_YYYYMMDD_HHMMSS.jpg`
  (symlink tới `/opt/state/DCIM`; fallback `/opt/state/DCIM` nếu chưa có
  `/opt/storage`). Nếu không nạp được FFmpeg, ảnh được lưu dạng PPM thay thế.
- **Quay video MP4:** chạm nút tròn đỏ để bắt đầu/dừng. App đẩy RGB vào
  encoder `mpeg4` (MPEG-4 Part 2, YUV420P, 24 fps, GOP 1 s, ~4 Mbps cho
  ≥640×480) rồi mux vào container MP4 (`avformat` muxer `mp4`) — không cần
  ffmpeg CLI, không có audio. File lưu vào
  `/opt/storage/Videos/VID_YYYYMMDD_HHMMSS.mp4` (fallback `/opt/state/DCIM`).
  Nút đổi thành hình vuông khi đang quay; HUD hiện `REC mm:ss`.
- **Chuyển camera / thoát:** nút `SW` xuất hiện khi có ≥2 node capture; nhấn
  giữ ~0,9 s để thoát.
- **Chế độ headless (dùng để test/SSH):**
  - `novacam --list`
  - `novacam --ppm OUT [--device ...]` — một frame PPM
  - `novacam --photo OUT [--device ...]` — một frame JPEG (hoặc PPM fallback)
  - `novacam --record SEC OUT [--device ...]` — quay MP4 đúng SEC giây rồi thoát
  - `novacam --raw FILE W H <rggb|bggr|grbg|gbrg> [--ppm OUT] [--jpg OUT]` —
    hiển thị/xuất ảnh RAW10 do `camctl capture` ghi ra (tích hợp đường camera
    trong máy ở mức dữ liệu RAW cho tới khi tầng CSID/VFE có frame).
- **FFmpeg runtime:** app `dlopen` `libavutil.so.61`, `libswresample.so.7`,
  `libavcodec.so.63`, `libavformat.so.63` theo thứ tự phụ thuộc từ
  `/usr/lib/ffmpeg` (bản trong initramfs) rồi `/opt/ffmpeg/lib`, có thể đổi
  bằng `NOVA_FFMPEG_LIBDIR`. Các lib này được đóng gói khi build với
  `NATIVE_MEDIA=1` (ảnh full); ảnh GUI không có MEDIA vẫn chạy app (preview +
  PPM) nhưng không xuất được JPEG/MP4.
- **Liên kết động có chủ đích:** musl static không `dlopen` được, nên riêng
  `novacam` được link động với loader musl (`/lib/ld-musl-aarch64.so.1`) —
  cùng cách làm của `nova-video`/`nova-livewall`. `build_native_userspace.sh`
  build workspace static trước, sau đó build lại `-p nova-ui --bin novacam`
  với `RUSTFLAGS="-C target-feature=-crt-static -C link-self-contained=no"` và
  linker `MUSL_LINKER` (mặc định `/root/zigcc-aarch64.sh`; thiếu linker thì
  giữ bản static, mất tính năng JPEG/MP4). `build_native_initramfs.sh` stage
  `libc.so` + symlink `ld-musl-aarch64.so.1` bất cứ khi nào `novacam` động và
  kiểm tra interpreter đúng là `/lib/ld-musl-aarch64.so.1`.

### Kiểm tra driver camera (2026-12-23)

- **Driver kernel có đủ** cho cả hai đường: `cam-req-mgr` (`/dev/video0`),
  `cam_sync` (`/dev/video1`), `cam-isp`, `cam-csiphy-driver`,
  `cam-sensor-driver`, `cam-actuator-driver`, `cam-flash-dev`, `cam-eeprom`,
  `cam-icp`/`cam-jpeg`/`cam-lrme`; và `uvcvideo` (USB UVC, bật trong
  `kernel/novalinux.config`).
- **Camera trong máy:** `camctl` probe/acquire/init/stream-on được IMX586,
  CSIPHY và ISP IFE 1.7.0, nhưng chưa có frame vì gói ISP INIT thiếu
  `num_hw_update_entries` (CSID/VFE không được lập trình) — xem bảng chặng và
  nguyên nhân ở mục "Pipeline camera native" phía dưới. App đã tích hợp đường
  RAW qua `--raw`; live view từ Spectra chưa khả dụng cho tới khi có blob cấu
  hình CSID/VFE.
- **Camera UVC:** dùng được ngay khi cắm webcam OTG; `novacam --list` và
  `nova-camera --scan` chẩn đoán node/định dạng/frame.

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

### Trạng thái đo trên máy (2026-12-23)

Số đo thật trên Redmi Note 7 Pro (NovaLinux, ảnh boot `boot-safe.img`
sha256 `ba83524e…`), dùng `camctl` + log kernel `/opt/state/kmsg.log`:

| Bước | Kết quả |
|---|---|
| `camctl caps` | slot 1 = `/dev/v4l-subdev10` (csiphy 0), slot 0 = subdev9 (csiphy 1), slot 2 = subdev11 (csiphy 2) |
| `camctl probe 1` | **OK** — đọc được chip id `0x0586` (IMX586) |
| `camctl probe 0/2` | timeout CCI `rc = -110` ở mọi địa chỉ thử (`0x20/0x34/0x40`) ⇒ module trước chưa được cấp nguồn/clock |
| `camctl bringup 1` | `sensor streaming 4000x3000 10-bit`, `csiphy configured (4 lanes, 1.14 Gbps, settle 20)`, `csiphy started` |
| `camctl capture 1` | `link … (sensor + isp)`, `isp started`, `csiphy started` rồi `fence not signalled: -110` |

Ba điểm cần nhớ khi đọc log:

- **`CAM_REQ_MGR_LINK` chỉ được link sensor + ISP.** `cam_csiphy` tạo device
  handle với `bridge_params.ops = NULL`, nên đưa CSIPHY vào link sẽ trả
  `-ENXIO` (`FATAL: device ops NULL`, `hw_idx` của csiphy). CSIPHY vẫn được
  điều khiển qua fd riêng.
- **`cam_csid_event_dispatch_process: idx N err 6` KHÔNG phải nguyên nhân mất
  khung.** `err 6` = `CAM_ISP_HW_ERROR_CSID_NON_FATAL` và dispatcher bỏ qua
  nhánh này theo thiết kế.
- **`RD cam_vfe_bus_init failed`/`Inval_prms` với `bus_rd_hw_info = NULL` là
  bình thường trên IFE 1.7.0.** RDI0 của `vfe170` là output của **bus-write**
  (`CAM_VFE_BUS_VER2_VFE_OUT_RDI0` trong `vfe170_bus_client_reg`), không phải
  engine bus-RD. Bản table `cam_vfe170.h` giống hệt bản LineageOS
  `lineage-20`; đừng thêm `vfe170_bus_rd_*` — đã thử và máy **lặp logo** vì
  đọc vùng thanh ghi 0x5000 không tồn tại trên IFE 170 (phải nạp lại
  `out/boot-safe.img` để cứu).
- Còn hai nghi vấn mở cho đường RDI0: `cam_vfe_top_ver2_init: Invalid mux
  type: 0` (tham số mux trong DT) và việc packet INIT/acquire của ISP đã
  thật sự yêu cầu `CAM_ISP_IFE_OUT_RES_RDI_0` + gắn buffer vào write-master
  hay chưa.

### Device tree camera trên violet

- DT đang chạy **không** lấy từ trường `dtb` của boot image: phân vùng `dtbo`
  chứa một DT-table Android (magic `0xd7b7ab1e`, các trường **big-endian**,
  `dt_entry_count = 1`, entry 342.145 B, `model = "VIOLET"`) và bootloader
  ghép blob này lên trên. Vì vậy 7 slot `qcom,cam-sensor@0..6` + 4 flash node
  nhìn thấy trong `/proc/device-tree` là của blob đó, không phải của DTB
  violet trong boot image (3 sensor, 1 flash).
- Muốn đổi cây camera thì phải đổi nội dung phân vùng `dtbo` (DT-table +
  FDT overlay), không phải `dtb` trong boot image.
- Node `qcom,cam-isp` **không** nằm trong blob dtbo — nó đến từ DTB của ảnh
  boot; `sm6150-camera.dtsi` khai báo VFE0/VFE1 là `compatible =
  "qcom,vfe170"` và VFE-lite là `"qcom,vfe-lite170"`.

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

App native `novacam` build bằng `build/build_native_userspace.sh` (xem mục
"Ứng dụng camera native"); kiểm tra nhanh trên host:

```bash
cd native && cargo check -p nova-ui --bin novacam --target aarch64-unknown-linux-musl
```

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

- Live view của camera trong máy (Spectra) vẫn bị chặn ở CSID/VFE (gói ISP
  INIT thiếu HW update entries); `novacam` mới tích hợp được đường RAW qua
  `--raw` (từ `camctl capture`). App C `nova-camera` chỉ dùng UVC.
- `novacam` quay MP4 bằng encoder `mpeg4` (MPEG-4 Part 2) vì FFmpeg trong ảnh
  không có libx264; không có audio (không capture UVC audio).
- JPEG/MP4 cần FFmpeg runtime (`NATIVE_MEDIA=1`); thiếu thì chỉ còn preview +
  ảnh PPM. `novacam` là binary động musl duy nhất trong BINS (cần `libc.so`
  trong ảnh) — lý do và cách build ở mục "Ứng dụng camera native".
- Không flash, không zoom số, không chỉnh phơi sáng; phụ thuộc khả năng
  của webcam.
- MJPEG full-size có thể > 8 MB/frame — buffer frame cap 8 MB.

### Chẩn đoán sâu CSID RX RDI0 (2026-12-24, kernel #25–#28)

Đi từ `camctl capture 1 /tmp/test.raw` → `fence not signalled: -110`, dùng
`/opt/kread` + debug runtime `cam_debug_util/parameters/debug_mdl` và
`CONFIG_DEBUG_FS` (kernel #28 tạm thời) để bác bỏ từng giả thuyết:

| Thành phần | Kết quả đo | Kết luận |
|---|---|---|
| CDM `config_done wait rc=9` | `rc=9` > 0 = **9 jiffies còn lại = THÀNH CÔNG**, không phải timeout (`msecs_to_jiffies(30)=9`). `cam_cdm_notify_clients: Calling client=ife cb cookie=0` bắn `complete()`. | Đã hiểu nhầm từ trước: CDM config **chạy xong**. |
| CDM regrandom `reg_val_pair` (`NOVA bus: pair[]`) | `pair[0] 0x221c=0xff01`, `pair[1] 0x2214=0xdf000000` (image_addr), `pair[2] 0x2258=0xe53f80` (frame_inc), `pair[3] 0x2208=0x3` (cfg); `changebase mem_cam_base=0xc4000`, `cmd_buf_addr` hợp lệ, BL tag 9/10/11 commit + inline IRQ `0xb`. | Lệnh CDM đúng, được thực thi. |
| `wm hw ... addr=0x0` | Ghi trực tiếp `cam_io_w_mb(0xdf000000, mem_base+0x2214)` trong `update_wm` rồi đọc lại ở `start_wm` **vẫn 0x0**, dù `w=0xff01`/`cfg=0x3` ghi qua cùng `mem_base` đọc đúng. | `image_addr` là thanh ghi shadowed/đặc biệt; **readback 0x0 là red herring**, không chứng minh CDM hỏng. |
| CSID RX `status RX` | `0xd000ff` / `0xc000ff` / `0xc00000`: bit 0–7 = cả 4 lane SOT+EOT; bit 20 `ECC`, **bit 22 `UNMAPPED_VC_DT`**, bit 23 `STREAM_UNDERFLOW` luôn bật. `status RDI0: 0`, `err 6` (non-fatal). | Không có **một gói CSI-2 hợp lệ nào** được giải mã tới RDI0 dù PHY bắt được SOT/EOT. |
| `ife_csid_debug=63` (bit 4/5 = short/long pkt capture) + quét **toàn bộ 4 VC × 64 DT = 256 tổ hợp** (`CAMCTL_ISP_VC`, `CAMCTL_ISP_DT`, `CAMCTL_FENCE_MS=120`) | **0 lần** `LONG_PKT_CAPTURED`, **0 lần** `status RDI0 != 0`, **mọi** IRQ đều có `UNMAPPED_VC_DT`. | Loại trừ sai VC/DT và sai rate (960/1140/1440 Mbps). Việc quét 24 hoán vị lane (`CAMCTL_ISP_LANE_CFG`) **đã thử nhưng không hoàn tất** do Dropbear ngắt kết nối (`Socket exception 10054`), nên lane map chưa bị loại trừ hoàn toàn. |
| Test pattern cảm biến (`CAMCTL_TESTPAT=1`) từ trước | Cùng dấu `UNMAPPED_VC_DT` + timeout. | Không phải bảng mode cảm biến. |

**Kết luận:** điểm chặn nằm ở **tầng MIPI CSI-2 PHY / giải mã packet header**,
trước cả CSID RDI mapping lẫn VFE WM: 4 lane data đảo được (SOT/EOT), nhưng
header gói không bao giờ giải mã thành VC/DT hợp lệ (`UNMAPPED_VC_DT` trên
mọi VC/DT). CDM, WM, `image_addr`, `frame_inc`, changebase, link sensor+ISP,
CSIPHY config/start đều đã đúng. Muốn có frame RAW cần cấu hình CSIPHY v2.0
hiệu chuẩn theo vendor + bảng thanh ghi IMX586 chính xác từ blob vendor
(hiện không có trong cây kernel OSS này); không thể sửa chỉ bằng register
VC/DT/CDM.

**Vệ sinh sau thử nghiệm:** mọi thay đổi kernel thử nghiệm (#26–#28: debug
`pair[]`, `direct img_addr`, `NOVA top: changebase`, `CONFIG_DEBUG_FS=y`) đã
revert; `camctl.c` giữ lại biến môi trường `CAMCTL_FENCE_MS` (mặc định 3000 ms,
không đổi hành vi) để quét nhanh sau này; rebuild helper `/opt/mntdbg3` (mount
debugfs) và `/tmp/camctl_sweep` chỉ nằm trên máy, không trong initramfs.
Đã flash lại **`out/boot-wsi.img`** `d9751b8e…` (kernel #25) và xác minh
PC raw readback; `nova-bt info` = `powered=true`, pin 100%, BT/pin/gesture/
WSI giữ nguyên. `misc` không đổi `9c2c7c8e…`, `out/boot-safe.img` không đổi.
