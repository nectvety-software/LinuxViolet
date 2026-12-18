# Thư viện cuộn màn hình (scrolling) — `org.novalinux.scrolling`

Thư viện cuộn dùng chung của NovaLinux, nguồn chuẩn
`tools/ui-kit/nova-scroll.h` + `tools/ui-kit/nova-scroll.c`, đóng gói thành
`.vqe` component `org.novalinux.scrolling` (`lib/libnova-scroll.a`,
`include/nova-scroll.h`, `docs/scrolling.md`) và nằm trong bundle
`org.novalinux.osui`.

Engine là C thuần, không phụ thuộc DRM/UI/`libm` (hàm mũ xấp xỉ đa thức có
range reduction) nên shell, app C hệ thống, `qeaf-run` và các front-end Rust
đều link cùng một archive. Nó điều phối ba lớp của một cú cuộn:

1. **Input & Gesture** — nhận/phân loại cảm ứng, touch slop, khóa trục, phân xử
   cử chỉ, nested scroll, cập nhật metrics/anchor.
2. **Vật lý chuyển động** — mẫu vận tốc gần nhất, quán tính giảm tốc theo hàm
   mũ, overscroll đàn hồi hoặc clamp cứng, trạng thái `work_allowed`.
3. **Nhịp dựng hình & hiển thị** — pacer VSync 60/120 Hz, viewport culling,
   tái sử dụng view.

## 1. API và cấu hình

```c
#include "nova-scroll.h"

nv_scroll_config_t cfg;
nv_scroll_config_default(&cfg);
cfg.axis = NV_SCROLL_AXIS_VERTICAL;  /* hoặc AUTO / HORIZONTAL */
cfg.touch_slop = 24;                 /* px (dp sau khi nhân mật độ) */
cfg.bounce = 1;                      /* 0: clamp cứng; 1: elastic overscroll */
cfg.refresh_hz = 60;                 /* 120 cho màn 120 Hz */
cfg.viewport_x = x; cfg.viewport_y = y;
cfg.viewport_w = w; cfg.viewport_h = h;
nv_scroll_set_guard(&sc, 24, 24, 8, 32); /* chừa mép cho gesture hệ thống */

nv_scroll_t sc;
nv_scroll_init(&sc, &cfg);
nv_scroll_set_metrics(&sc, viewport_h, content_h); /* max = content - viewport */
```

| Nhóm | Hàm / trường chính |
|---|---|
| Khởi tạo | `nv_scroll_config_default()`, `nv_scroll_init()` |
| Metrics / phạm vi | `nv_scroll_set_metrics()`, `nv_scroll_set_range()`, `nv_scroll_max_offset()` |
| Cử chỉ hệ thống / lồng nhau | `nv_scroll_set_guard()`, `nv_scroll_set_viewport_rect()`, `nv_scroll_set_parent()`, `nv_scroll_claim()` |
| Cảm ứng | `nv_scroll_touch_down()`, `nv_scroll_touch_move()`, `nv_scroll_touch_up()`, `nv_scroll_touch_cancel()` |
| Vật lý / điều khiển | `nv_scroll_tick()`, `nv_scroll_scroll_to()`, `nv_scroll_set_offset()`, `nv_scroll_scroll_by()`, `nv_scroll_cancel_motion()` |
| Truy vấn | `nv_scroll_offset()`, `nv_scroll_visual_offset()`, `nv_scroll_overscroll()`, `nv_scroll_velocity()`, `nv_scroll_state()`, `nv_scroll_is_touching/dragging/scrolling/animating()`, `nv_scroll_work_allowed()`, `nv_scroll_touch_rejected()` |
| Đổi nội dung / xoay | `nv_scroll_anchor_save()`, `nv_scroll_reflow()`, `nv_scroll_resize()` |
| Culling / recycle | `nv_scroll_visible_range_uniform()`, `nv_scroll_visible_range_var()`, `nv_scroll_recycled_slot()` |
| Nhịp khung hình | `nv_scroll_pacer_init()`, `nv_scroll_pacer_wait_us()`, `nv_scroll_pacer_advance()`, `nv_scroll_frame_interval_us()`, `nv_scroll_set_refresh_hz()` |

Giá trị mặc định (`nv_scroll_config_default`): trục dọc, slop 24 px,
`friction_x1000 = 4200` (4.2/s), `min_fling_velocity = 400` px/s,
`max_fling_velocity = 12000` px/s, `stop_velocity = 40` px/s, bounce bật,
`bounce_omega_x1000 = 18000` (18 rad/s), `bounce_scale = 35`%,
`max_overscroll = 0` (tự động `viewport/3`, tối thiểu 16 px),
`refresh_hz = 60`, `max_frame_dt_ms = 50`.

## 2. Input & Gesture

### 2.1 Touch slop và khóa trục

- `touch_down()` chỉ nhận điểm nằm trong `viewport_rect` (nếu có khai báo) và
  không nằm trong dải bảo vệ `guard_*`; trả `0` nếu điểm thuộc về cử chỉ hệ
  thống hoặc nằm ngoài vùng cuộn.
- Khi ngón tay di chuyển chưa vượt `touch_slop`, scroller đứng yên (tap/nhấn
  giữ vẫn là tap, không bị biến thành cuộn).
- Khi vượt slop, `AXIS_AUTO` khóa vào trục có biên độ lớn hơn; `VERTICAL` /
  `HORIZONTAL` **từ chối** cú vuốt nếu trục trội khác trục cấu hình
  (`NV_SCROLL_STATE_REJECTED`, `nv_scroll_touch_rejected() == 1`), tránh việc
  vuốt dọc bị kéo thành mở panel/seamless ngang. Phần di chuyển vượt slop mới
  bắt đầu được áp dụng, không bị nhảy một khoảng bằng slop.

### 2.2 Cộng dồn delta và clamp

- Mỗi sự kiện dùng delta tương đối `current - last` (không dùng
  `current - start`) nên không tích lũy sai khi có jitter hoặc đổi hướng.
- Offset logic luôn nằm trong `[min_offset, max_offset]`. Phần vượt biên:
  - nếu có `parent` tương thích thì phần dư được chuyển cho parent (nested
    scroll);
  - nếu là scroller gốc và `bounce == 1` thì vào `raw_overscroll` rồi được
    nén cao su `raw * limit / (limit + |raw|)`;
  - nếu `bounce == 0` thì bị cắt (clamp cứng), không có chuyện nhảy vọt.
- Khi đổi hướng trong vùng overscroll, phần ngược lại được tiêu thụ để đưa
  overscroll về 0 trước khi offset logic rời biên.

### 2.3 Chạm dừng khi đang quán tính (touch-down during fling)

`touch_down()` hủy ngay fling/bounce (và lan xuống các scroller con liên quan),
khóa vị trí tại `offset` hiện tại, không snap về đầu/cuối. Trong shell,
`org.novalinux.ui` bổ sung sự kiện `NV_EV_DOWN` (`nv_capture_down_event(1)`)
phát ra ngay tại `SYN_REPORT` đầu tiên của cảm ứng, trước `NV_EV_DRAG`, nên
chạm bắt quán tính dừng đúng tại điểm chạm thay vì chờ vượt slop. Tap phát
sinh ngay sau khi bắt quán tính được shell chặn để không mở nhầm ứng dụng.

### 2.4 Phân xử cử chỉ và nested scroll

- **Guard mép**: `nv_scroll_set_guard(l, r, t, b)` cùng `nv_scroll_claim()` cho
  biết vùng cảm ứng thuộc hệ thống (`NV_SCROLL_CLAIM_REJECTED`) hay thuộc nội
  dung (`NV_SCROLL_CLAIM_ACCEPTED`).
- **Nested scroll**: `nv_scroll_set_parent(&child, &parent)` tạo chuỗi cha–con.
  Con tiêu thụ delta trước cho tới biên; phần dư chuyển sang cha. Khi kéo
  ngược lại, con lấy lại phần delta khi còn ở biên. Lúc nhả, scroller di
  chuyển gần nhất trong chuỗi (ưu tiên cha khi hòa) nhận fling/bounce.
- **Gesture arbiter**: scroller khác trục bị `touch_down()` từ chối phần xử
  lý; chỉ scroller sở hữu trục mới nhận delta, nên xung đột giữa danh sách
  dọc và carousel ngang không làm cả hai cùng trượt.

### 2.5 Đổi nội dung / xoay màn hình

- `nv_scroll_anchor_save(&sc, anchor_content_pos)` lưu tọa độ nội dung của
  item mốc tại vị trí màn hình hiện tại.
- `nv_scroll_reflow(&sc, viewport, content, new_anchor_content_pos)` cập nhật
  metrics rồi đặt offset sao cho item mốc trở lại đúng tọa độ màn hình cũ;
  nếu không có anchor thì clamp offset vào phạm vi mới.
- `nv_scroll_resize()` là dạng đơn giản chỉ cập nhật metrics + clamp. Khi
  viewport xoay, gọi `reflow`/`resize` cùng chiều cao mới và vẽ lại theo
  `nv_scroll_offset()`.

## 3. Vật lý chuyển động

- **Mẫu vận tốc**: giữ tối đa 8 mẫu `(t_ms, value)` gần nhất trong cửa sổ
  ≤ 120 ms; bỏ qua nếu có khoảng lặng > 80 ms trước khi nhả (ngón tay đã dừng
  lại thì không fling). Vận tốc được chặn bởi `min/max_fling_velocity` và
  `stop_velocity`.
- **Giảm tốc tự nhiên**: `v(t) = v0 * exp(-t/tau)` với hằng số
  `tau = 1000 / friction_x1000` giây (mặc định 0.238 s), tích phân chính xác
  thành công thức đóng: `dx = v0 * tau * (1 - exp(-dt/tau))`. Nhờ vậy tổng
  quãng đường fling không phụ thuộc tần số tick (60 Hz và 120 Hz kết thúc
  lệch < 2 px), và phần lẻ được giữ trong `frac_q8` (Q8 sub-pixel) thay vì
  mất hoặc làm tròn mỗi tick.
- **Chạm biên**: nếu fling tới `min/max`:
  - `bounce == 0`: dừng tại biên, `velocity = 0`;
  - `bounce == 1`: phần vận tốc còn lại chuyển thành lò xo overscroll tới hạn
    (critically damped) `x(t) = (x0 + (v0 + ω·x0)·t)·exp(-ω·t)`,
    `bounce_scale`% vận tốc được truyền vào lò xo, biên độ bị giới hạn bởi
    `max_overscroll`; khi lò xo về sát 0 thì trạng thái trở lại `IDLE`.
- **Tick an toàn**: `nv_scroll_tick(&sc, dt_ms)` nhận `dt` thực tế (ms), clamp
  xuống `max_frame_dt_ms` để khung bị treo không làm nhảy vọt vật lý; trả về
  `1` nếu còn animation hoặc vị trí thay đổi để caller quyết định repaint.
- **`nv_scroll_work_allowed()`**: trả `0` khi đang `DOWN`/`DRAGGING` (ưu tiên
  phản hồi cảm ứng, tránh decode/render nặng chiếm CPU), `1` khi `IDLE` hoặc
  lúc rảnh giữa các animation; caller có thể dùng để hoãn công việc nặng khỏi
  UI thread (ví dụ decode ảnh, dựng item, network) và chỉ tiếp tục khi cờ bật.

## 4. Nhịp dựng hình và hiển thị

### 4.1 VSync frame pacing

- `nv_scroll_set_refresh_hz()` / `cfg.refresh_hz` đặt 60 Hz (~16,6 ms) hoặc
  120 Hz (~8,3 ms); `nv_scroll_frame_interval_us()` trả chu kỳ microsecond.
- `nv_scroll_pacer_init(&pacer, hz, now_us)` đặt mốc kế tiếp;
  `nv_scroll_pacer_wait_us()` trả thời gian cần ngủ tới khung kế tiếp (0 nếu
  đã tới hạn); `nv_scroll_pacer_advance()` tiến theo cadence cố định
  `next += interval` (bắt kịp các khung bị lỡ bằng vòng `while`), tránh trôi
  dần theo thời gian xử lý.
- Vòng vẽ lý tưởng: ngủ theo `wait_us` → đo `now_us` → `tick(dt_ms)` bằng
  delta thời gian thực → cập nhật nội dung → present → `advance()`.

### 4.2 Culling và tái sử dụng view

- `nv_scroll_visible_range_uniform(&sc, item_extent, spacing, count, overscan,
  &first, &last)` tính nửa khoảng `[first, last)` các item giao với viewport
  (mở rộng `overscan` px mỗi phía), kể cả item cao hơn viewport hoặc có
  spacing; `first/last` luôn bị kẹp trong `[0, count]`.
- `nv_scroll_visible_range_var()` làm việc với mảng `item_extents` cho danh
  sách item cao không đều.
- `nv_scroll_recycled_slot(index, pool_capacity)` trả khe pool ổn định
  `index % pool_capacity` (modulo dương), nhờ đó chỉ cần pool vài view hơn
  số item đang hiển thị; item ngoài `[first, last)` không bị vẽ lại.
- Khung nhìn sử dụng `nv_scroll_visual_offset()` (đã gồm overscroll) để vẽ
  hiệu ứng kéo quá biên, còn logic hit-test/lưu trạng thái dùng
  `nv_scroll_offset()` đã clamp.

## 5. Tích hợp trong NovaLinux

- **Shell (`tools/shell-vq/nova-shell-vq.c`)**: `apps_view` và `settings_view`
  dùng `nv_scroll_t` trục dọc (`touch_slop = SDP(8)`, `bounce = 0` vì VQE node
  `scroll_y` clamp cứng, `refresh_hz = 60`). `NV_EV_DOWN` gọi
  `nv_scroll_touch_down()` (hủy fling ngay); `NV_EV_DRAG` gọi
  `nv_scroll_touch_move()`; `NV_EV_DROP` gọi `nv_scroll_touch_up()` và bật
  `app_fling_step()` (gọi `nv_scroll_tick()` mỗi vòng) nếu còn animation;
  đổi màn hình reset trạng thái; fallback swipe không có DOWN vẫn đi qua
  `nv_scroll_scroll_by()`.
- **`org.novalinux.ui`**: thêm `NV_EV_DOWN` và `nv_capture_down_event(int on)`
  (mặc định tắt để không ảnh hưởng poller cũ; shell bật cho Apps/Settings).
- **Package**: nằm trong `source_specs()` của `tools/vqe-os/vqe_os.py`, tự động
  được pack, resolve vào `/root/build/vqe-osui`, link vào mọi app/shell/
  `qeaf-run` qua `build/make_rootfs.sh`, `tools/qeaf/build.sh`,
  `tools/browser-rs/crates/browser-ui/build.rs`, và được cài vào
  `/usr/share/vqe/` + `installed.json`.

## 6. Bảng đối chiếu nhanh: lỗi thường gặp và hướng xử lý

| Triệu chứng | Nguyên nhân thường gặp | Cách thư viện / tích hợp xử lý |
|---|---|---|
| **Khựng từng nhịp** (stutter/không đều) | Vẽ không theo nhịp quét; `dt` nhảy theo thời gian xử lý; làm việc nặng chặn UI thread; vẽ toàn bộ danh sách | Dùng `nv_scroll_pacer_*` theo `refresh_hz` (60/120 Hz) và `tick(dt_ms)` thực; clamp `max_frame_dt_ms`; hoãn việc nặng khi `nv_scroll_work_allowed()==0`; chỉ vẽ `[first,last)` từ `nv_scroll_visible_range_*()` và dùng pool `nv_scroll_recycled_slot()` |
| **Chạm giữ khi đang trôi bị giật ngược** | Fling cũ vẫn tick sau khi touch-down; snap về biên; chỉ hủy sau khi vượt slop | `nv_scroll_touch_down()` hủy fling/bounce ngay và giữ nguyên offset; UI phải phát `NV_EV_DOWN` trong vùng capture (`nv_capture_down_event(1)`) để không chờ `NV_EV_DRAG`; chặn tap oan sau khi bắt quán tính |
| **Vuốt dọc bị kéo nhầm sang ngang / mở panel** | Không khóa trục; hai scroller cùng nhận delta; không chừa mép cử chỉ hệ thống | Cấu hình `NV_SCROLL_AXIS_VERTICAL`/`HORIZONTAL` hoặc `AUTO` + `touch_slop`; trục sai bị `REJECTED`; `nv_scroll_set_guard()`/`nv_scroll_claim()` từ chối vùng mép; `nv_scroll_set_parent()` cho nested scroll chỉ chuyển phần dư khi con chạm biên |
| **Cuộn tới cuối bị kẹt / nhảy vọt** | Cộng dồn sai (`current - start`), quên clamp, phần dư bị mất hoặc nhân đôi, overscroll nhảy về 0 | Delta tương đối từng sự kiện + clamp `[min,max]`; phần dư chuyển parent một lần hoặc nén cao su; khi đổi hướng trong overscroll tiêu thụ phần ngược trước; chạm biên dùng dừng mềm/lò xo tới hạn; `reflow()` giữ anchor khi content đổi kích thước/xoay |

## 7. Kiểm thử

```sh
# Host unit test (không cần libm)
gcc -O1 -Wall -Wextra -o /tmp/test_scroll \
    tools/ui-kit/test_scroll.c tools/ui-kit/nova-scroll.c
/tmp/test_scroll   # SCROLL_TEST_PASS

# Build static aarch64 và chạy trên máy nếu muốn
aarch64-linux-gnu-gcc-12 -static -O2 -I tools/ui-kit \
    -o /tmp/test_scroll_a64 tools/ui-kit/test_scroll.c tools/ui-kit/nova-scroll.c
```

Test bao phủ: slop/khóa trục/từ chối trục sai/AUTO; clamp; touch-down giữa
fling không snapback; guard + viewport claim; nested child→parent và chiều
ngược; fling 60 Hz so với 120 Hz (lệch cuối < 2 px); clamp `dt` khi khung treo;
overscroll bounce; fling chạm biên nảy; anchor reflow khi xoay/đổi nội dung;
culling uniform/variable + recycled slot; pacer 60/120 Hz và cadence cố định;
`work_allowed`/trạng thái animation.
