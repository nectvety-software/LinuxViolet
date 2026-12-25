# NovaGesture Core - hướng dẫn kỹ thuật

> Thành phần này được đóng gói thành `.vqe` `org.novalinux.gesture` (0.1.0); xem [`os-libraries.md`](os-libraries.md).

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


## ## Home Indicator bottom arbitration (2026-12-18)

The bottom gesture zone (57 dp) is now owned by `org.novalinux.home-indicator`
through `nv_hi_gesture_t`:

- Quick upward swipe past 87 dp -> `NG_HOME`.
- Upward swipe past 87 dp then stationary 350 ms -> `NG_RECENTS` (live via
  `ng_peek`/`nv_hi_peek`).
- Horizontal swipe along the bar > 36 dp -> `NG_PREV_APP` (right) or
  `NG_NEXT_APP` (left); apps hand off via `/opt/state/after_app` `prev`/`next`
  and the shell resumes the neighbouring recent app.
- Touch slop 10 dp locks the axis; touches outside the bottom inset are never
  claimed; `gesture.conf` `commit_px`/`hold_ms` still override the defaults.

`nova-ui` exposes these as `NV_GESTURE_APP_PREV/NEXT` and draws the pill in
`nv_present()`. Tests: `test_home_indicator` (`HOME_INDICATOR_TEST_PASS`) and
`test_gesture` (added horizontal bar cases).

## Home Screen icon drag (2026-12-18)

Long-press on a Home icon then hold/move streams `NV_EV_LONG` + `NV_EV_DRAG` +
`NV_EV_DROP` to the shell. While a drag is active the shell ignores page-swipe
gestures and uses a 28 dp edge zone (16–40 dp) with 450 ms dwell to flip pages
or create a new page at the last page; `shell debug drag x y` / `drop x y` can
replay the sequence. See `docs/ui.md` §15.21 and `CHANGELOG/2026-12-18.md`.

## Landscape QEAF game touch arbitration (2026-12-24)

Fixed "joystick in landscape games spontaneously triggering the Gesture Bar /
Home Indicator" (reported on Pier Six: Night Tide, `org.vqeaf.ben-sau`). Three
root causes in `tools/qeaf/src/qeaf-run.c`:

1. **Old binary on device** — the `qeaf_pill_band` patch built into WSL staging
   was never packed into the flashed initramfs; the device still ran the
   2026-12-23 `qeaf-run` (`d62f7459…`) whose entire 171 px bottom strip claimed
   Home/Recents/App-switch on every width.
2. **Single-touch state machine** — all pointers were emitted with `code = 0`
   and shared one `g_tx/g_ty`/`g_touch_active` state, so a second finger
   (fire button) overwrote the joystick coordinates and cancelled its contact.
3. **Wrong touch coordinate mapping** — `view_rect()` letterboxed into
   `top=72..h-72` while `qeaf_host_present()` (`canvas_view`) draws the canvas
   full-bleed, shifting touches by ~40 px X / ~35 px Y.

New input core in `qeaf-run.c`: per-`(device, slot)` `struct mt_finger` with
MT protocol B tracking, a unique `pointer id` per contact (`QEAF_INPUT_TOUCH`
`code = pid`, matching `qeaf_gamepad_feed` / Pier Six `ev->code & 3`),
`F_APP`/`F_SYS`/`F_IME`/`F_OVERLAY`/`F_IGNORE` ownership, automatic
`ng_cancel()` when ≥2 fingers are down (multi-touch always yields to the app),
and `finger_map_pos()`/`view_rect()` aligned with `canvas_view()`.

In landscape, the bottom system gesture is claimed **only** inside the centred
Home Indicator pill safe strip (`landscape_pill_zone()`: `y ∈ [lh-safe_bottom, lh)`
and `x ∈ [bar_x - bar_w/4, bar_x + bar_w + bar_w/4]`); joysticks/buttons along
the rest of the bottom edge are delivered straight to the app from touch-down.

Tests: `tools/qeaf/test-input-mt.sh` (`23 checks, 0 failures`), plus
`test_home_indicator` / `test_gesture` regression. Verified on device with
`mtuinput` (uinput MT protocol B) driving Pier Six scenarios A1 (joystick
sideways steer + push-up-hold), A2 (joystick + fire 2-finger), A3 (long
horizontal steer), A4 (deliberate pill swipe-up → Home still works).
