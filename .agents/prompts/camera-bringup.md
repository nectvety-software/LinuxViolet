# Prompt — bring-up camera Qualcomm (violet / SM6150)

**Đọc trước khi sửa bất cứ thứ gì trong `tools/camera/` hoặc khối
`cam_isp`/`cam_sensor` của kernel.** Mọi kết luận dưới đây đều từ số đo trên
máy thật; đừng suy diễn lại từ tài liệu Qualcomm.

## 1. Luật bắt buộc

1. **Đo trước, sửa sau.** Mỗi thay đổi phải có số đo trước/sau trên máy
   (`camctl …`, log kernel, `sha256` ảnh đã nạp). Không nạp kernel "đoán thử".
2. **Chỉ link sensor + ISP trong `CAM_REQ_MGR_LINK`.** `cam_csiphy` tạo device
   handle với `bridge_params.ops = NULL`; đưa CSIPHY vào link ⇒ `-ENXIO`
   (`FATAL: device ops NULL`). CSIPHY điều khiển qua fd riêng.
3. **Không thêm bus-RD cho `vfe170`.** RDI0 của IFE 1.7.0 là output của
   bus-write (`CAM_VFE_BUS_VER2_VFE_OUT_RDI0` trong `vfe170_bus_client_reg`),
   không phải engine bus-RD. Đã thử thêm `vfe170_bus_rd_*` và máy **lặp logo**
   (đọc vùng thanh ghi 0x5000 không tồn tại trên IFE 170).
4. **`err 6` của CSID là non-fatal** (`CAM_ISP_HW_ERROR_CSID_NON_FATAL`) —
   không phải nguyên nhân mất khung; đừng "sửa" nó.
5. **Không đổi DT qua boot image.** Cây camera đang chạy do phân vùng `dtbo`
   quyết định (DT-table Android, magic `0xd7b7ab1e`, trường big-endian, một
   entry FDT `model = "VIOLET"`). `dtb` trong boot image không có hiệu lực với
   camera sensor.
6. **Giữ bản cứu máy.** Luôn có sẵn một ảnh boot đã biết boot được
   (`out/boot-safe.img`) trước khi nạp kernel mới.

## 2. Trình tự đo (đúng thứ tự)

```sh
camctl caps                                # slot -> subdev, csiphy
camctl probe 1                             # IMX586: mong đợi "PROBE ok"
camctl bringup 1                           # sensor + CSIPHY streaming
camctl capture 1 /tmp/f.raw 4000 3000      # pipeline ISP + RDI0
```

Đọc log kernel (máy **không** có `dmesg`/`cat`/`grep`):

- `/opt/state/kmsg.log` do `/usr/bin/nova-klog` ghi liên tục; đọc bằng
  `while IFS= read -r l; do echo "$l"; done < /opt/state/kmsg.log`
  hoặc `get` cả file về PC rồi lọc bằng `grep`.
- Journal khởi động chỉ giữ ~1 MiB; nếu cần log cũ hơn thì xem
  `kmsg.log.1` / `kmsg.log.prev`.

## 3. Điểm chặn đã biết (2026-12-23)

- Probe slot 0/2 (camera trước và phụ) **timeout CCI** ở mọi địa chỉ
  `0x20/0x34/0x40` ⇒ module chưa được cấp nguồn/clock đúng theo blob DT hiện
  tại; đây là việc của DT, không phải của `camctl`.
- `capture` dừng ở `fence not signalled: -110`; hai nghi vấn mở:
  `cam_vfe_top_ver2_init: Invalid mux type: 0` (tham số mux trong DT) và việc
  packet INIT/acquire của ISP đã yêu cầu `CAM_ISP_IFE_OUT_RES_RDI_0` + gắn
  buffer vào write-master hay chưa.

## 4. Nạp ảnh / cứu máy (không cần thẻ nhớ, không cần fastboot)

Đường nhanh nhất là recovery + HTTP từ PC:

1. Trên máy: đặt BCB `boot-recovery` (tool `nova-bcb`, ví dụ đè lên
   `/usr/bin/mediactl`) rồi `/usr/bin/mediactl reboot`.
2. Recovery lên ở `192.168.42.1` (USB RNDIS; PC `192.168.42.2`).
3. Trên PC: `python -m http.server 8730 --bind 192.168.42.2` trong thư mục
   chứa ảnh.
4. Trên máy: `flash-image boot http://192.168.42.2:8730/<img> <sha256> -y`
   → kết quả đúng phải là `VERIFIED: … written and read back byte for byte`.
5. Xoá BCB: `dd if=/dev/zero of=/dev/mmcblk0p50 bs=2048 count=1` (kiểm lại
   bằng `dd … | xxd | head -1` phải là toàn `00`).
6. Reboot: `/sbin/reboot` có thể không chạy trong recovery tối giản — dùng
   `echo b > /proc/sysrq-trigger`.
7. Nếu máy **lặp ở logo**: nạp lại ảnh `out/boot-safe.img`, đưa máy vào
   recovery bằng phím cứng (Vol Up + Power), rồi lặp lại bước 3–6.

## 5. Nguồn tham chiếu đáng tin

- `cam_vfe170.h` bản LineageOS `lineage-20`
  (`raw.githubusercontent.com/LineageOS/android_kernel_xiaomi_sm6150/lineage-20/…`)
  — giống hệt bản trong cây; dùng để kiểm chứng "cây mình thiếu gì".
- `tools/camera/imx586_regs.h` — bảng 258 thanh ghi mode 4000×3000 10-bit.
- DT trên máy: `/proc/device-tree/soc/qcom,cci@ac4a000/qcom,cam-sensor@N`.
