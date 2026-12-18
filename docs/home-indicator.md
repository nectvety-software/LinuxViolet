# Home Indicator & Safe Area — `org.novalinux.home-indicator`

Thư viện dùng chung cho **thanh chỉ báo điều hướng đáy màn hình (Home
Indicator)** của NovaLinux: hình ảnh overlay mặc định trên mọi ứng dụng, vùng
an toàn nội dung (safe area), và bộ phân xử cử chỉ cảm ứng ở dải đáy.

- Nguồn chuẩn: `tools/ui-kit/nova-home-indicator.h` + `nova-home-indicator.c`
- Gói `.vqe`: `novalinux-home-indicator-0.1.0.vqe`,
  `lib/libnova-home-indicator.a`, nằm trong bundle `org.novalinux.osui`.
- Phụ thuộc: không (C thuần, chỉ cần `-lm` cho bo tròn/độ sáng).

## 1. Hình ảnh & vùng an toàn

Mặc định theo đơn vị dp, quy đổi `unit = min(w, h) / 360` (1080×2340 →
`unit = 3`):

| Thành phần | dp | px @1080 | Ý nghĩa |
|---|---:|---:|---|
| Thanh pill | 134 × 5, bo tròn | 402 × 15 | Nằm giữa theo ngang, cách đáy 8 dp |
| `safe_bottom` | 24 | 72 | Vùng an toàn nội dung ở đáy |
| `gesture_inset` | 57 | 171 | Dải cảm ứng dành cho điều hướng hệ thống |
| `touch_slop` | 10 | 30 | Ngưỡng phân biệt tap với kéo trên thanh |
| `commit` dọc | 87 | 261 | Quãng vuốt lên để chốt Home/Recents |
| `horizontal_slop` | 36 | 108 | Quãng vuốt ngang trên thanh để đổi app |
| `hold_ms` | 350 ms | — | Giữ yên sau khi vượt `commit` → Recent Apps |

API hình học:

```c
#include "nova-home-indicator.h"

int safe = nv_hi_default_safe_bottom(W(), H());       /* 72px @1080x2340 */
int bottom = nv_hi_default_content_bottom(W(), H());  /* H - safe */
int inset = nv_hi_default_gesture_inset(W(), H());    /* 171px */

nv_hi_config_t cfg;
nv_hi_config_default(&cfg);
nv_hi_metrics_t m;
nv_hi_metrics(&cfg, W(), H(), &m);      /* m.bar_x/y/w/h, m.content_bottom, ... */
```

- Ứng dụng nên kết thúc nội dung/nút bấm ở `content_bottom = H - safe_bottom`
  (hoặc trừ `safe_bottom` khỏi lề đáy) để thanh không đè chữ/nút. Shell VQE đã
  trừ `nv_gesture_strip_height()` cho list Apps/Settings; Files nâng bottom nav
  lên trên `safe_bottom`; Camera chừa 24 dp; Wallpaper/Browser chừa gesture
  strip; QEAF runtime thu letterbox canvas lên trên dải an toàn.
- **Vẽ overlay:** `nv_hi_draw_fb(mem, w, h, stride_bytes, rgb565, &cfg)` vẽ
  trực tiếp thanh pill lên framebuffer logic (XRGB8888 hoặc RGB565), bo tròn
  khử răng cưa. `auto_contrast` lấy mẫu độ sáng ngay phía trên thanh: nền tối
  → pill sáng `#F4F6FA` alpha ~205; nền sáng → pill tối `#111318` alpha ~190.
  `nv_hi_draw_xrgb()` / `nv_hi_draw_rgb565()` dùng khi tự quản lý con trỏ.

`nova-ui` gọi overlay này trong `nv_present()` trước `nv_volume_draw()`: mọi
app dùng `nova-ui` (Files, Camera, Wallpaper, Music, Browser C/Rust, video,
livewall, QEAF runtime) và cả frame VQE shell đều tự có Home Indicator mà
không cần code riêng. Các app từng tự vẽ pill (Browser C, launcher cũ) đã bỏ
bản vẽ trùng.

## 2. Bắt cử chỉ & phân xử input

`nv_hi_gesture_t` là máy trạng thái thuần cho vùng đáy:

```c
nv_hi_config_t cfg;
nv_hi_config_default(&cfg);
nv_hi_gesture_t g;
nv_hi_gesture_init(&g, &cfg);

int claim = nv_hi_touch_down(&g, x, y, t_ms, W(), H());
/* NV_HI_CLAIM_APP nếu ngoài vùng đáy; NV_HI_CLAIM_SYSTEM nếu trong dải đáy */

if (nv_hi_touch_move(&g, x2, y2, t2)) {
    /* Hệ thống đã giành quyền: KHÔNG đẩy delta này vào list/scroll bên trong */
}
int live = nv_hi_peek(&g, t3);      /* NV_HI_ACTION_RECENTS khi giữ đủ 350ms */
int action = nv_hi_touch_up(&g, x3, y3, t4);
```

Quy tắc:

- **Touch slop + khóa trục:** dưới 10 dp chưa nhận; khi vượt slop, trục trội
  được khóa (dọc hoặc ngang) và `nv_hi_claimed()` bật → input arbitration
  chặn scroll/tap xuyên xuống nội dung. Điểm ngoài dải đáy luôn thuộc app
  (`NV_HI_CLAIM_APP`) và không bao giờ bị indicator chiếm.
- **Vuốt lên nhanh:** vượt `commit` theo trục dọc rồi nhả trước `hold_ms` →
  `NV_HI_ACTION_HOME`.
- **Vuốt lên và giữ:** sau khi vượt `commit`, ngón tay đứng yên ≥ 350 ms
  (`hold_slop` 3 dp) → `nv_hi_peek()` trả `NV_HI_ACTION_RECENTS` ngay khi còn
  giữ (live), nhả tay vẫn là Recents. Vuốt chậm liên tục không dừng vẫn là
  Home. Vuốt ngược lại dưới `commit` → `CANCEL`.
- **Vuốt ngang dọc thanh:** trục ngang trội vượt `horizontal_slop` 36 dp:
  - vuốt sang phải → `NV_HI_ACTION_PREV_APP` (app mới hơn/kế trước)
  - vuốt sang trái → `NV_HI_ACTION_NEXT_APP` (app cũ hơn/kế tiếp)
- `nv_hi_action_is_app_switch()` nhận diện hai action đổi app.
- `nv_hi_cancel()` hủy gesture đang dở; `nv_hi_progress()` cho 0..100 để làm
  animation kéo; `nv_hi_state()`/`nv_hi_axis()` phục vụ debug.

`NovaGesture Core` (`org.novalinux.gesture`) gọi thư viện này cho
`NG_ZONE_BOTTOM` và map sang `NG_HOME`, `NG_RECENTS`, `NG_PREV_APP`,
`NG_NEXT_APP`; `nova-ui` chuyển tiếp thành `NV_GESTURE_*` tương ứng. Các
ngưỡng `gesture.conf` (`commit_px`, `hold_ms`) vẫn được tôn trọng qua trường
override trong `nv_hi_config_t`.

## 3. Chuyển nhanh ứng dụng gần đây (shell handoff)

- Các app nhận `NV_GESTURE_APP_PREV/NEXT` (hoặc `NG_PREV_APP/NG_NEXT_APP` trong
  QEAF runtime) ghi `/opt/state/after_app` = `prev`/`next` rồi `nv_ui_release()`
  + `SIGSTOP` giống Home/Recents; khi được shell đánh thức, app `nv_ui_init()`
  và vẽ lại.
- `shell_core.c` sau khi app dừng đọc `after_app`: chọn app kế cận trong
  `recent_ids` (bỏ qua app hiện tại, vòng lại danh sách), đặt
  `pending_launch` + `shell_launch_no_anim = 1` để resume job kế tiếp hoặc mở
  app chưa chạy; nếu chỉ có 1 app thì mở Recent Apps. `prev` chọn app mới hơn
  (lùi về đầu danh sách), `next` chọn app cũ hơn.
- Khi shell đang hiển thị Recent Apps, vuốt ngang thanh đổi trang thẻ; ở các
  màn shell khác không làm gì.

## 4. Tích hợp & kiểm thử

```sh
# Unit test (host)
gcc -O1 -Wall -Wextra -o /tmp/test_hi \
    tools/ui-kit/test_home_indicator.c tools/ui-kit/nova-home-indicator.c -lm
/tmp/test_hi          # HOME_INDICATOR_TEST_PASS

# NovaGesture + Home Indicator
gcc -O1 -Wall -Wextra -o /tmp/test_gesture tools/ui-kit/test_gesture.c \
    tools/ui-kit/nova-gesture.c tools/ui-kit/nova-home-indicator.c -lm
/tmp/test_gesture     # ALL TESTS PASSED

# Preview shell (bar xuất hiện trên Home/Recents/Control/Settings)
bash tools/shell/preview.sh
```

- Test host bao phủ: geometry dp/portrait/landscape, bar rect, safe area,
  vẽ XRGB/RGB565 với nền tối/sáng (tự tương phản, giữ nguyên ngoài bo tròn),
  claim ngoài/trong dải đáy, slop, khóa trục, HOME, RECENTS live + release,
  slow drag, NEXT/PREV ngang, cancel/reverse, diagonal, vùng giữa không bị
  chiếm, disable, override `commit_px`/`hold_ms`, progress/cancel.
- Test `test_gesture` thêm 2 ca vuốt ngang trái/phải trên thanh đáy; các ca
  cũ Home/Recents/Back/Control/xoay vẫn qua.
- `vqe_os.py pack` tạo `novalinux-home-indicator-0.1.0.vqe` (11 gói: 10
  component + bundle); mọi build C/shell/QEAF/Browser Rust resolve cùng gói.
- Giới hạn: thanh là overlay một màu (không phải view blur); chỉ nhận một
  ngón; trong lúc bàn phím mở thanh vẫn nằm đáy; app tự vẽ nội dung sát đáy
  phải tự dùng safe-area helper để tránh bị che.
