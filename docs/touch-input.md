# NovaLinux — cảm ứng đa điểm (multi-touch) và đường ống nhập liệu

Tài liệu mô tả cách LinuxViolet xử lý chạm/cảm ứng theo ba lớp: **phần cứng →
thuật toán sự kiện → đường ống input của OS**. Mã nguồn chính nằm ở
`tools/ui-kit/nova-ui.c` (đọc evdev, máy trạng thái chạm) và
`tools/ui-kit/nova-gesture.c` (cử chỉ điều hướng); shell ở
`tools/shell-vq/nova-shell-vq.c` dùng các sự kiện này cho bàn phím và VQE.

## 1. Lớp phần cứng (panel cảm ứng)

| Thành phần | Giá trị / nơi |
|---|---|
| Thiết bị input | `NVTCapacitiveTouchScreen`, I2C (bus `0x18`), `/dev/input/event1` |
| Giao thức | Linux multi-touch protocol **B**: `ABS_MT_SLOT`, `ABS_MT_TRACKING_ID`, `ABS_MT_POSITION_X/Y`, `ABS_MT_TOUCH_MAJOR`, `ABS_MT_PRESSURE` (đọc từ `/sys/class/input/input1/capabilities/abs`) |
| Số điểm chạm | IC báo tối đa 10 slot; `nova-ui.c` theo dõi `MAX_SLOTS = 10` |
| Toạ độ thô | Đọc giới hạn trục bằng `EVIOCGABS` (`ax_min/ax_max`, `ay_min/ay_max`), quy đổi về panel 1080×2340 rồi qua `nv_touch_map()` (xoay/định hướng màn hình) |
| Nhịp quét | IC cảm ứng quét ma trận điện dung và gửi theo gói `EV_SYN/SYN_REPORT` (thường 120–240 Hz). Mỗi gói có thể chứa thay đổi của nhiều slot cùng lúc |
| Danh tính điểm chạm | Mỗi ngón có `slot` + `TRACKING_ID` mới khi đặt xuống; dùng để ghép down/move/up cho từng ngón, không lẫn giữa các ngón |

## 2. Lớp thuật toán xử lý sự kiện (`nova-ui.c`)

- **Máy trạng thái theo từng slot**: `slot_on[]` (đang chạm), `slot_x/y[]` (đã map
  ra màn hình), `finger_t0[]` (thời điểm đặt ngón), `finger_sx/sy[]` (điểm đặt),
  `finger_moved[]` (đã vượt ngưỡng nhích). `ABS_MT_TRACKING_ID = -1` kết thúc
  slot đó.
- **Lọc nhiễu / slop**: một ngón chỉ bị coi là "đã di chuyển" khi lệch khỏi điểm
  đặt quá `NV_DRAG_SLOP` (60 px); rung tay nhỏ vẫn được giữ là chạm. Toạ độ luôn
  được kẹp theo giới hạn trục đọc từ panel.
- **Chạm nhiều ngón = nhiều tap**: ngón đặt xuống, đứng yên rồi nhấc trong
  `< NV_LONG_MS` (500 ms), khi không có pinch hay vuốt 3 ngón, được đưa vào hàng
  đợi `NV_TAP_Q` (16 chỗ) và trả ra lần lượt như các `NV_EV_TAP` riêng — nhờ đó
  hai phím có thể được gõ cùng lúc hoặc hai nút cùng bấm trong game.
- **Pinch**: đúng 2 ngón → tính bình phương khoảng cách `pinch_d2` so với lúc
  bắt đầu (`pinch_d0`), trả `NV_EV_PINCH` theo tỉ lệ; đồng thời đặt
  `multi_blocked` để hai ngón đó không sinh tap.
- **Vuốt 3 ngón**: `three_track` theo trọng tâm; vượt 200 px → `NV_EV_SCREENSHOT`,
  cũng khoá tap cho các ngón trong cụm.
- **Cử chỉ điều hướng (1 ngón)**: `ng_begin/move/end` trong
  `nova-gesture.c`; `finish_touch()` phân loại tap / cử chỉ / drop, có ngưỡng
  kéo giãn theo `min(w,h)/360` và vận tốc nhả (8 mẫu cuối trong 120 ms → `g_vel_x/y`)
  cho cuộn quán tính.
- **Long press**: > `NV_LONG_MS` (hoặc `/opt/state/long_press_ms`) và chưa nhích
  quá slop → `NV_EV_LONG`; sau đó ngón tiếp tục thành `NV_EV_DRAG` và kết thúc
  bằng `NV_EV_DROP`. Bàn phím dùng đường này cho Backspace nhấn giữ xoá lặp.
- **Không dự đoán toạ độ** (không nội suy/vẽ đè điểm cảm ứng): độ trễ được xử lý
  bằng cách đánh thức ngay khi có dữ liệu, không thêm bước lọc trễ.

## 3. Lớp đường ống input của OS

```
evdev (event1) ──► nv_poll()/nv_poll_raw() ──► hàng đợi tap đa ngón
                                   │
                                   ├─► NV_EV_* (một sự kiện mỗi lần gọi)
                                   │        │
                                   │        ├─► shell: handle_event → VQE hit-test / kb_hit
                                   │        └─► app: vòng lặp riêng, draw() → nv_present()
                                   └─► nv_touch_snapshot(ids,xs,ys,max): bảng ngón đang chạm
```

- **Đọc và đánh thức**: `nv_wait(ms)` dùng `select()` trên các fd input; khi
  panel gửi gói mới, vòng lặp app/shell thức ngay (không sleep trọn `ms`). Shell
  dùng 120 ms khi rảnh, 12 ms khi đang chạy ripple/hold-repeat.
- **Gộp và thứ tự** (`nv_poll_raw`): đọc hết các sự kiện đang có rồi trả **tối đa
  một** sự kiện; các sự kiện dư nằm trong buffer của kernel hoặc hàng đợi tap.
  Nhờ vậy không dồn một loạt tap vào cùng khung hình.
- **Phân phát**: `nv_poll()` chèn thêm lớp HUD âm lượng (phím cứng 114/115 và
  chạm trên HUD). Sự kiện còn lại đi tới `handle_event()` của shell hoặc vòng lặp
  ứng dụng.
- **Hit-testing**: shell dùng `vqe_node_hit(vq_root(), x, y)` cho nút VQE và
  `kb_hit(&kg, page, x, y)` cho bàn phím hệ thống (có bù khe giữa các phím).
  Mỗi tap đi qua lớp ripple (`vq_feedback_tap` / `vq_kb_key_feedback`).
- **Vẽ**: framebuffer kép + `DRM_IOCTL_MODE_PAGE_FLIP` và `wait_vblank()` để đổi
  khung đúng VSYNC; input được xử lý giữa các lần đổi khung nên không tranh chấp
  với việc trình bày.
- **Boost CPU theo input**: `nv_poll()` gọi `nv_cpu_boost()` khi có sự kiện —
  nâng sàn `scaling_min_freq` của cả hai cụm lên mức tối đa trong 180 ms rồi
  trả lại như cũ (`cpu_boost_expire()`), vì `schedutil` thường chỉ thấy tải nhỏ
  của cú chạm và giữ CPU ở 300 MHz.
- **Bàn phím gõ nhanh**: `kb_hit()` snap các tap rơi vào khe; Backspace nhấn giữ
  lặp theo đường cong tăng tốc (140 ms → 70 ms → 25 ms, sau ~2,5 s chuyển sang
  xoá cả từ — chi tiết ở `CHANGELOG/2026-12-30.md` mục 09:45).

## 4. API cho ứng dụng

```c
int nv_poll(int *x, int *y);      /* NV_EV_TAP/DRAG/DROP/LONG/PINCH/GESTURE… */
int nv_touch_snapshot(int *ids, int *xs, int *ys, int max);
```

- `nv_touch_snapshot()` trả danh sách ngón đang chạm (id slot ổn định trong một
  lần chạm) cho ứng dụng game/vẽ cần theo dõi nhiều ngón đồng thời.
- Ứng dụng chỉ dùng `nv_poll()` vẫn nhận được nhiều tap cùng lúc (mỗi ngón một
  sự kiện) như trước đây với một ngón.
- QEAF (`.qen`/`.vqe`): runtime `tools/qeaf/src/qeaf-run.c` theo dõi từng slot
  evdev và phát một dòng `QEAF_INPUT_TOUCH` riêng cho mỗi ngón, `event->code`
  là id con trỏ (chỉ số slot 0–9, ổn định trong một lần chạm). Ngón chính vẫn
  đi qua NovaGesture/bàn phím ảo như cũ; các ngón phụ đi thẳng tới app (hoặc
  vào bàn phím nếu chạm trong vùng bàn phím), nên có thể gõ nhiều phím hoặc giữ
  nhiều nút cùng lúc. Ứng dụng game dùng bảng `qeaf_g_pointers_t`
  (`qeaf_g_pointers_feed()` / `qeaf_g_pointers_any_in()`) trong
  `tools/qeaf/include/qeaf_game.h` để đọc tối đa 4 ngón đang chạm.

## 5. Kiểm chứng

- `bash tools/shell/preview.sh` (host) không đổi hình ảnh các màn hình.
- Biên dịch chéo `aarch64-linux-gnu-gcc-12 -c tools/ui-kit/nova-ui.c` rc=0.
- Trên máy: gõ phím, giữ Backspace (lặp tăng tốc) và bàn phím vẫn hoạt động bình
  thường sau khi thay lớp input.
