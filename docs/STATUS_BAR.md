# Status bar dùng chung

Nguồn duy nhất cho chỉ báo hệ thống là `tools/ui-kit/nova-status.c` (khai báo
trong `tools/ui-kit/nova-ui.h`). Mọi app hiển thị toàn màn hình đều dùng cùng
một dải 24 dp ở đỉnh, cùng số liệu và cùng bố cục.

## API

```c
int  nv_status_height(void);                 /* 24 * ui_unit */
void nv_status_collect(struct nv_status_info *si);
void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim);
```

`nv_status_collect()` đọc:

- pin: `capacity`, `voltage_now`, `current_now`, `status`; có hiệu chỉnh OCV khi
  gauge lệch ở hai đầu dải;
- Wi-Fi: `wlan0..3` đang `up`;
- cột sóng: interface default route trong `/proc/net/route`, 4 vạch khi có IP;
- trạng thái sạc.

`nv_status_bar()` vẽ giờ, phần trăm pin, icon pin, Wi-Fi và cột sóng.

## Thành phần đang dùng

| Thành phần | Cách dùng |
|---|---|
| Launcher | Gọi trực tiếp `nv_status_collect` + `nv_status_bar`. |
| Browser C (`tools/browser`) | Gọi trực tiếp. |
| Browser Rust (`tools/browser-rs`) | Qua `native/vui.c`. |
| App cài ngoài (`.qeapp` chạy bằng `qeaf-run`) | `qeaf_host_present()` giữ dải trên, letterbox canvas 720×1560 bên dưới rồi vẽ status bar của runtime. |
| `nova-files`, `nova-gallery`, `nova-music`, `nova-camera` | Gọi trực tiếp trong top bar. |
| VQE shell / shell-vq | Vẽ bằng VQE node nhưng gọi `nv_status_collect()` nên số liệu khớp. |

## Thêm vào app mới

1. Link thêm `tools/ui-kit/nova-status.c`.
2. Dành `nv_status_height()` pixel đầu tiên cho dải status.
3. Gọi `nv_status_collect()` rồi `nv_status_bar(&si, fg, dim)`.
4. Không tự mở sysfs pin/Wi-Fi riêng; nếu cần thêm chỉ báo, sửa
   `nova-status.c` để mọi app nhận cùng lúc.

## Giới hạn

ABI v6 không có API status bar cho app QEAPP. Runtime `qeaf-run` vẽ dải này
thay cho app, nên app không được vẽ đè lên 24 dp đầu; canvas app bắt đầu bên
dưới dải đó.
