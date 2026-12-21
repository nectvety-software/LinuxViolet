# Status bar dùng chung

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.statusbar` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

Nguồn duy nhất cho chỉ báo hệ thống là `tools/ui-kit/nova-status.c` (khai báo
trong `tools/ui-kit/nova-ui.h`). Mọi app hiển thị toàn màn hình đều dùng cùng
một dải 24 dp ở đỉnh, cùng số liệu và cùng bố cục.

## API

```c
int  nv_status_height(void);                 /* 24 * ui_unit */
void nv_status_collect(struct nv_status_info *si);
void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim);
void nv_status_bar_ex(const struct nv_status_info *si, uint32_t fg, uint32_t dim,
                      int dark_ui);
```

`nv_status_bar_ex(..., dark_ui=1)` dùng màu ngữ nghĩa của UI tối
(`nv_batt_color`/`nv_sb_accent` bản `dark`) kể cả khi theme OS đang sáng —
dành cho app luôn tối như `firefox-ui`. `nv_status_bar()` giữ nguyên hành vi
cũ (`dark = nv_theme_is_dark()`). Giờ in theo `/opt/state/time24` và múi giờ
của tiến trình (`TZ` lấy từ `/opt/state/tz`, mặc định `ICT-7`), cùng logic
`shell_clock_str()` của VQE shell.

`nv_status_collect()` đọc:

- pin: `capacity`, `voltage_now`, `current_now`, `status`; kẹp 0..100, hiệu
  chỉnh OCV có bù IR (`~150 mΩ`, `current_now` âm = đang sạc) và chỉ ghi đè khi
  gauge lệch nặng ở hai đầu dải, không phụ thuộc dòng tức thời để tránh nhảy
  giữa gauge và OCV; `status` khớp chính xác `Charging` (không nhầm
  `Not charging`/`Unknown`), `Full` trả 100%;
- Wi-Fi: `wlan0..3` đang `up`;
- cột sóng: interface default route trong `/proc/net/route`, 4 vạch khi có IP;
- trạng thái sạc.

`nv_status_bar()` vẽ giờ, phần trăm pin, icon pin, Wi-Fi và cột sóng.

## Thành phần đang dùng

| Thành phần | Cách dùng |
|---|---|
| Launcher | Gọi trực tiếp `nv_status_collect` + `nv_status_bar`. |
| Browser C (`tools/browser`) | Gọi trực tiếp. |
| Music/Video player Rust (`tools/media-rs`) | Qua `native/vui.c`. |
| App cài ngoài (`.qeapp` chạy bằng `qeaf-run`) | `qeaf_host_present()` giữ dải trên, letterbox canvas 720×1560 bên dưới rồi vẽ status bar của runtime. |
| `nova-files`, `nova-gallery`, `nova-music`, `nova-camera` | Gọi trực tiếp trong top bar. |
| VQE shell / shell-vq | Vẽ bằng VQE node nhưng gọi `nv_status_collect()` nên số liệu khớp. |
| Firefox UI (`tools/firefox-rs`) | `ffx_draw_status()` gọi `nv_status_bar_ex(&si, 0xFFFFFF, 0xB7C7DB, 1)` trên nền `0x0f1317` — đúng bảng màu mặc định nền tối của OS (`status_bar_ex` + palette DARK); `ffx_open()` đặt `TZ` từ `/opt/state/tz` (mặc định `ICT-7`) rồi `tzset()`; vẽ lại mỗi 1 s. `nova-firefox` cũng truyền `TZ` khi spawn `firefox-ui`/`nova-touch`/`firefox-esr`. |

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


## Pin và icon pin (Material Icons)

- **Số liệu:** `nv_status_collect()` lấy `cap = nv_batt_capacity()` (0..100,
  hoặc -1 khi không có pin). `nv_batt_capacity()` trả 100 khi `status=Full`;
  nếu không, ước lượng OCV từ `voltage_now` sau khi bù điện trở trong
  (~150 mΩ; `current_now` µA, âm khi sạc): `ocv_mv = voltage_now/1000 +
  current_now*150/1000000`, rồi tra bảng SOC (`soc_from_ocv_mv`, profile pin
  violet 4000 mAh). Quy tắc chọn:
  - `cap < 0` → dùng `est`;
  - gauge kẹt đáy (`cap <= 5` và `est > cap + 2`) → dùng `est` trên toàn dải
    (sửa lỗi QG kẹt 2% hàng giờ khi pin đang sạc 4.06–4.42 V / thực ~55–100%);
  - gauge kẹt đỉnh (`cap >= 98` và `est < cap - 5`) → dùng `est`;
  - hai đầu dải: `est >= 95 && cap <= 80` hoặc `est <= 15 && cap >= 60` → dùng
    `est`; còn lại dùng `cap`.
  Không còn điều kiện `|I| < 150 mA` nên phần trăm không nhảy giữa gauge thô
  và OCV khi dòng sạc/tải đổi. Trên máy đang sạc taper (`capacity=2`,
  `voltage_now≈4.426 V`, `current_now≈-0.2 A`) hàm trả 100% thay vì 2%.
- **Đang sạc hay không:** `si.charging = (status bắt đầu bằng "Charging")`.
  Trước đây `strstr(status, "Charg")` khớp nhầm cả `Not charging` và code cũ
  còn coi `Full`/`Unknown` là đang sạc; `batt_charging()` trong shell sửa
  tương tự. `Full` hiển thị pin đầy (không có tia sét).
- **Icon từ font Material Icons** (`/usr/share/fonts/MaterialIcons.ttf`,
  https://fonts.google.com/icons), đã kiểm tra cmap bằng fontTools và render
  thử. Mapping nằm trong **một hàm dùng chung** `nv_batt_glyph_cp()`
  (`tools/ui-kit/nova-status.c`), shell và app đều gọi hàm này:
  - Đang sạc: `battery_charging_full` `0xE1A3`.
  - Không sạc, theo %: `0–14` `battery_0_bar` `0xEBDC`, `15–29`
    `battery_1_bar` `0xEBD9`, `30–44` `battery_2_bar` `0xEBE0`, `45–59`
    `battery_3_bar` `0xEBDD`, `60–74` `battery_4_bar` `0xEBE2`, `75–89`
    `battery_5_bar` `0xEBD4`, `90–99` `battery_6_bar` `0xEBD2`, `100%`
    `battery_full` `0xE1A4`; `cap < 0` dùng `battery_unknown` `0xE1A6`.
  - **Màu đồng bộ** qua `nv_batt_color()`/`nv_sb_accent()` theo palette shell
    (dark/light): đang sạc accent xanh `0x4C8DFF`/`0x2663D6`; `<=15%` danger
    `0xFF6363`/`0xC83434`; `100%` good `0x53D692`/`0x168A58`; còn lại ink/fg;
    Wi-Fi đã kết nối dùng cùng accent shell. Phần trăm vẫn hiển thị cạnh icon;
    khoảng cách Wi-Fi/cột sóng tự canh theo bề rộng chuỗi phần trăm đo bằng
    font.
- **Đồng bộ:** `tools/ui-kit/nova-status.c` (mọi app, Browser C, QEAF,
  launcher), `tools/shell-vq/screens_chrome.c` (status bar VQE shell) và
  `tools/shell/shell_core.c` (`batt_text()` / `batt_charging()`) dùng chung
  quy tắc, glyph và màu. `tools/media-rs/crates/nova-ui-rs/build.rs` thêm
  `rerun-if-changed` cho `nova-status.c` và `nova-ui.h` để binary music/video
  rebuild khi status bar đổi.
- **Lưu ý triển khai:** binary app cũ trên máy (build trước đợt sửa Material
  Icons) vẫn vẽ icon pin viền tự tạo và dùng điều kiện `|I|<150 mA` nên hiển
  thị 2% trong khi shell 100%. Đã hot-swap toàn bộ binary app/shell/qeaf-run
  từ rootfs mới (atomic rename); app đang chạy sẵn giữ inode cũ tới khi
  thoát/mở lại (hoặc reboot/flash ảnh mới).
