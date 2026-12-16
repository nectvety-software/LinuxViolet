# USB kết nối PC: "Use USB for" (charge / MTP / tether)

Cắm cáp USB vào PC, điện thoại chuyển vai trò **device (gadget)** qua
DWC3/UDC của SM6150. Launcher hiện sheet **"Use USB for"** để chọn PC được
thấy gì, và lựa chọn được lưu lại cho lần cắm sau.

- Script đổi chế độ: `rootfs-overlay/usr/bin/usb-mode`
  (`charge | mtp | tether | boot`).
- UI: sheet overlay trong `tools/launcher/launcher.c` (`draw_usb_sheet`,
  `usb_sheet_open`, `usb_sheet_tap`, `usb_poll`).
- Responder MTP: `tools/mtp/mtp-responder.c` (FunctionFS, không phải UMS).
- Trạng thái lưu ở `/opt/state/usb_mode`, log `/tmp/usb-mode.log`.

## 1. Ba chế độ

| Chế độ | VID:PID | Function (configfs) | PC thấy | Dùng cho |
|---|---|---|---|---|
| **charge only** | — | không bind UDC | chỉ sạc | sạc an toàn, không chia sẻ dữ liệu |
| **File transfer (MTP)** | `18d1:4ee1` | `ffs.mtp` (FunctionFS) | thiết bị MTP, cây thư mục ảo | chép ảnh/nhạc/tệp qua Explorer, không cần driver RNDIS |
| **USB tethering** | `1d6b:0104` | `rndis.usb0` + `acm.usb0` | card mạng RNDIS + cổng COM | SSH `root@192.168.42.1`, store HTTP, serial console (mặc định) |

"tether" là chế độ boot mặc định: `init` dựng gadget RNDIS+ACM ngay từ đầu
để SSH có sẵn. `usb-mode boot` (chạy sau khi mount `/opt`) chỉ áp lại lựa
chọn đã lưu; nếu đã là tether thì không làm gì.

## 2. Nhận diện cáp và mở sheet

`usb_poll()` chạy mỗi ~1 s trong vòng lặp launcher:

1. **Cắm cáp** (rising edge): kiểm tra `/sys/class/power_supply/usb/present`,
   `.../usb/online`, `usb_charger/present`, `charger/online`, trạng thái pin
   `Charging`/`Full`, và `/sys/class/udc/*/state != not attached`.
   Sheet mở ngay nếu màn hình đang mở khoá và không ở OOBE/BUSY; nếu đang
   khoá hoặc OOBE thì chờ (pending) tới khi về Home.
2. **Rút cáp**: sheet tự đóng.
3. Sheet cũng mở được bằng tay: **Settings → Hotspot → USB options** (nút
   đáy của trang chi tiết Hotspot); đây là lối vào duy nhất ngoài sự kiện cắm
   cáp vì danh sách Settings không cuộn được nên không thêm hàng thứ 12.

Sheet vẽ đè lên màn hình hiện tại (overlay), không phải một `SCR_*`; chạm ra
ngoài để đóng, chạm một hàng để đổi chế độ.

## 3. Đổi chế độ: configfs và FunctionFS

`usb-mode` (BusyBox `sh`) thao tác trên `/sys/kernel/config/usb_gadget/g1`:

```
stop_mtp        # kill mtp-responder (pidfile), umount /dev/ffs-mtp
gadget_off      # echo "" > UDC, xoá symlink configs/c.1/*, rmdir functions/*
gadget_new VID PID "product"   # idVendor/idProduct/bcdDevice/bcdUSB + strings
```

- **charge**: chỉ `gadget_off`; UDC không bind, PC chỉ thấy nguồn sạc.
- **tether**: `gadget_new 1d6b 0104`, tạo `functions/rndis.usb0` và
  `functions/acm.usb0`, symlink vào `configs/c.1`, bind UDC, rồi `net_up`
  (đặt `192.168.42.1/24`, chạy `udhcpd`, getty `ttyGS0`).
- **mtp**: `gadget_new 18d1 4ee1`; tạo `functions/ffs.mtp`; mount
  `functionfs` instance tên **`mtp`** vào `/dev/ffs-mtp` (tên phải khớp
  `ffs.mtp`); chạy `mtp-responder --ffs /dev/ffs-mtp --root /opt/storage`;
  chờ responder ghi descriptor và tạo `/tmp/mtp-ready`; sau đó mới symlink
  `ffs.mtp` vào config và bind UDC. Thứ tự này bắt buộc: FunctionFS phải có
  descriptor trước khi gadget bind.

## 4. MTP: cây thư mục ảo, không phải UMS

MTP **không** export phân vùng `ext4`/`F2FS` thô qua Mass Storage. Điện thoại
chạy responder PTP/MTP (class 6/1/1) trên FunctionFS:

- Endpoint ep1 OUT, ep2 IN, ep3 event; descriptor MTP được ghi từ userspace.
- Responder mở `/opt/storage` bằng `opendir/stat`, trả `ObjectHandles`,
  `ObjectInfo` (tên, kích thước, ngày), `GetObject`/`SendObject` — PC chỉ
  thấy cây thư mục, không thấy block device.
- Gốc chia sẻ là `/opt/storage` (không phải `/opt`) để không lộ
  `/opt/state` (PIN, khoá), `/opt/apps` (binary) hay cấu hình:
  `Documents/`, `Downloads/`, `Videos/`, `Music -> /opt/music`,
  `Pictures -> /opt/state/DCIM`.
- Tên tệp do PC gửi khi `SendObjectInfo` bị kiểm tra: chứa `/`, `\`, hoặc
  `.`/`..` bị từ chối (`RC_INVALID_PARAM`) để không thoát khỏi cây chia sẻ.

## 5. Kiểm chứng

Host (không cần máy):

```sh
sh -n rootfs-overlay/usr/bin/usb-mode
bash tools/launcher/preview.sh        # usb_sheet.ppm, land_usb_sheet.ppm
gcc -O1 -o /tmp/mtp tools/mtp/mtp-responder.c
python3 tools/mtp/test_mtp.py /tmp/mtp   # PASS mtp-responder
bash tools/build-ui.sh                   # aarch64, không lỗi
```

Trên máy (khi có xác nhận):

```sh
usb-mode charge   # PC mất thiết bị
usb-mode mtp      # Windows hiện "NovaLinux MTP"; chép thử một tệp
usb-mode tether   # SSH lại 192.168.42.1
cat /opt/state/usb_mode; cat /tmp/usb-mode.log
```

## 6. Hạn chế đã biết

- **Tốc độ copy PC → máy (đo 2026-12-16)**: pha dữ liệu của
  SendObject đạt ~35–40 MB/s (64 MB trong ~1.7 s theo đồng hồ đơn
  điệu của responder, hash khớp). Ba lỗi đã sửa để đạt được mức này:
  (1) SendObject phải trả response OK **trước** pha dữ liệu (Windows
  WUDF chờ response mới gửi dữ liệu; làm ngược lại deadlock tới
  timeout ~60 s/op và trông như “chậm”); (2) Windows gửi SendObject
  không kèm tham số handle — phải dùng handle pending từ
  SendObjectInfo; (3) ghi IN chạy trên thread riêng có hàng đợi để
  luồng chính luôn đọc được OUT, và packet rỗng (ZLP) kết thúc pha
  dữ liệu không còn bị coi là lỗi đóng phiên.
- `GetStorageInfo` ghi hai trường 64-bit **low-word trước** (parser
  của Windows 10/11 MTP 1.0 đọc theo thứ tự đó; ghi high trước làm
  Explorer hiện “7.20 EB free of 26 bytes”).
- Shell COM của Windows cache `Size` của file MTP rất lâu (có thể báo
  0 dù file đã đủ trên thiết bị); tốc độ nên đo bằng timestamp của
  thiết bị hoặc hash, không dựa vào `FolderItem.Size`.
- Phát hiện cắm cáp dựa trên `power_supply`; **sạc bằng củ sạc (không có
  data)** cũng có thể mở sheet vì không phân biệt được nguồn sạc và PC.
- Ở chế độ MTP không có ACM console/RNDIS; muốn SSH phải đổi lại tether.
- MTP chỉ một storage, tối đa 512 object trong cache; tên dài/Unicode phụ
  thuộc PC.
- Kernel đã có `CONFIG_USB_CONFIGFS_F_FS=y`; không cần rebuild kernel cho
  MTP. `f_mass_storage` có trong kernel nhưng không dùng (UMS bị loại).
