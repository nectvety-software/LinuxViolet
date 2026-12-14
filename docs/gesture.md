# NovaGesture Core - hướng dẫn kỹ thuật

Thư viện nhận diện cử chỉ điều hướng native của LinuxViolet (milestone
**LinuxViolet Gesture Navigation Engine v1.0**), nằm trong
`tools/ui-kit/nova-gesture.{h,c}` và được `nova-ui` gọi qua `nv_poll()`.

## 1. Kiến trúc

| Thành phần | Nơi | Vai trò |
|---|---|---|
| evdev_reader / touch_tracker | `nova-ui.c` (`input_scan`, `nv_poll`) | Đọc `/dev/input/event*`, theo dõi slot/MT protocol B, tọa độ, số ngón, thời điểm |
| gesture_state_machine | `nova-gesture.c` | IDLE → TOUCH_STARTED → (EDGE_DETECTED) → TRACKING → SWIPE_DETECTED → HOLD_DETECTED → GESTURE_COMMITTED / GESTURE_CANCELLED |
| edge_recognizer | `ng_begin` | Vùng đáy/cạnh trái/cạnh phải/đỉnh co giãn theo kích thước màn hình, không hard-code |
| home/recent/back/app_switch | `ng_end`, `ng_peek` | Khoảng cách chốt, trục chi phối (≥2× trục kia), thời gian giữ |
| arbitration | `ng_begin` + `finish_touch` | Chỉ chuỗi chạm bắt đầu trong vùng kích hoạt thuộc navigation; mỗi chuỗi chốt tối đa một hành động; ≥2 ngón huỷ (nhường pinch) |
| dispatch | `gesture_classify` trong `nova-ui.c` | Ánh xạ sang `NV_GESTURE_*` cho shell/app |
| animation progress | `ng_progress`, `ng_side_progress`, `ng_holding` | 0-100 cho hiệu ứng kéo theo ngón tay |
| config | `/opt/state/gesture.conf` | `ng_config_load/save`, `ng_reload_config` |

Luồng: `evdev → nv_poll → ng_begin/move/end → NV_EV_GESTURE → shell/app`.
Chạm không bắt đầu ở vùng cạnh vẫn được chuyển nguyên cho ứng dụng
(EV_DRAG/TAP/scroll).

## 2. Hành vi

| Thao tác | Hành động |
|---|---|
| Vuốt từ đáy lên, thả nhanh | HOME |
| Vuốt từ đáy lên, giữ ≥ hold | RECENTS (không kill process) |
| Vuốt cạnh trái sang phải / cạnh phải sang trái | BACK |
| Vuốt cạnh vào trong và giữ | APP_SWITCH (bộ chuyển ứng dụng) |
| Kéo xuống từ đỉnh | NOTIF (Control Center) |
| Vuốt giữa màn hình | Không thuộc navigation (scroll/page như cũ) |

Ngưỡng mặc định tỉ lệ theo `min(w,h)/360`; trên 1080×2340 tương đương các
ngưỡng cũ (cạnh 90 px, đỉnh 150 px, đáy 171 px, chốt 261/240/219 px, giữ
350 ms) nên hành vi trên máy không đổi.

## 3. Cấu hình (`/opt/state/gesture.conf`)

```
enabled=1 home=1 recents=1 back=1 app_switch=1
left_edge=1 right_edge=1 top_edge=1
edge_w=0 top_h=0 commit_px=0 hold_ms=0
```

Giá trị 0 = tự động theo kích thước màn hình. Gọi `ng_reload_config()` sau
khi đổi cấu hình.

## 4. Tích hợp

- `nova-ui` biên dịch được kể cả khi app không link engine (các `ng_*` có
  khai báo `__attribute__((weak))` trong `nova-ui.c`): khi đó dùng bộ phân
  loại cũ.
- App native dùng engine chỉ cần link thêm `nova-gesture.c`.
- API công khai: `tools/ui-kit/nova-gesture.h`.
- QEAF apps nhận touch qua evdev như mọi app, không bị chặn.

## 5. Kiểm thử

```
gcc -O1 -o /tmp/test_gesture tools/ui-kit/test_gesture.c tools/ui-kit/nova-gesture.c && /tmp/test_gesture
```

12 tình huống: home nhanh, recents khi giữ, back hai cạnh, app switch khi
giữ, huỷ khi thiếu ngưỡng, cuộn nội dung không kích hoạt, vuốt ngang trong
app không bị chiếm, 50 lần chạm liên tiếp ổn định, không kích hoạt hai lần,
xoay màn hình cập nhật vùng cạnh, đa ngón huỷ, tắt từng tính năng, progress.

Trên máy: `tools/vtouch.c` (/dev/uinput) gửi chạm thật, kiểm tra qua
`/opt/state/debug/state.txt` và khung hình.
