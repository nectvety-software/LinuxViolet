# Thu phóng website (Pinch-to-Zoom, Double-Tap & nút Zoom) cho tầng trình duyệt

> Crate độc lập: `tools/zoom-rs` (`nova-zoom` 0.1.0, edition 2021, lib
> `nova_zoom`, chỉ phụ thuộc `nova-selection` qua path `../selection-rs`).
> Kiểm thử: `cargo test` trong `tools/zoom-rs` — **27 test** (23 tích hợp
> `tests/zoom_tests.rs` + 4 unit trong `src/gecko.rs`).
> Liên quan: [`BROWSER_SELECTION.md`](BROWSER_SELECTION.md),
> [`GECKO_BROWSER_ROADMAP.md`](GECKO_BROWSER_ROADMAP.md),
> [`scrolling.md`](scrolling.md).

Tài liệu này mô tả thiết kế và mã nguồn tính năng thu phóng trang web cho
trình duyệt LinuxViolet (mục tiêu Redmi Note 7 Pro / violet, Adreno 612):
pinch 2 ngón, double-tap, kéo pan khi đã zoom, overscroll đàn hồi, làm nét lại
tile sau khi zoom dừng, nút/phím Zoom +/-, nhớ `page_zoom` theo domain và cờ
trợ năng **Force Enable Zoom**.

## 1. Hai lớp zoom tách biệt

| Lớp | Trường | Ý nghĩa | Khi nào đổi |
|---|---|---|---|
| **Visual Viewport Zoom** (`pinch_scale`) | `ViewportZoom::visual_scale` | GPU transform tức thời trên layer đã rasterize, **không re-layout DOM** mỗi frame → giữ 60 FPS trên Adreno 612 | pinch, double-tap, spring-back |
| **Layout / Page Zoom** | `ViewportZoom::page_zoom` (75 / 100 / 125 / 150 %) | Engine re-layout trang theo bề rộng CSS viewport mới (fit width); caller cung cấp `content_size` mới | nút `Zoom +`, `Zoom -`, `Reset (100%)`, phím tắt |

Cả hai gộp thành một phép biến đổi hiệu lực duy nhất:

```text
total_scale = page_zoom * visual_scale
layout_pt   = (doc_pt - (scroll + overscroll)) * total_scale
screen_pt   = layout_to_screen(layout_pt)        // xoay 0/90/180/270 + gốc content rect
```

`ViewportZoom::effective_viewport()` trả về `nova_selection::Viewport` mang
đúng transform đó. Hit-test link, cuộn, chọn văn bản (`SelectionHandles`,
`HighlightRects`), `FloatingToolbar` và renderer đều dùng chung một phép đổi
toạ độ — không nơi nào tự tính zoom riêng.

### Không gian toạ độ

| Không gian | Đơn vị | Hàm |
|---|---|---|
| **screen** | pixel thiết bị, đã xoay, gốc màn hình | `screen_to_doc`, `screen_to_layout`, `screen_to_visual` |
| **layout** | pixel cửa sổ nội dung chưa xoay (gốc `content` top-left) | `layout_to_screen`, `screen_to_layout` |
| **visual viewport** | pixel CSS tương đối so với góc trên-trái đang thấy | `screen_to_visual`, `visual_to_screen`, `visual_to_doc`, `doc_to_visual`, `visual_viewport_info()` |
| **document** | pixel CSS chưa zoom, chưa xoay của trang đã layout | `doc_to_screen`, `screen_to_doc`, `doc_to_screen_rect`, `screen_to_doc_rect`, `visible_doc_rect()` |

### Focal point anchoring

Pinch neo theo toạ độ **layout** (không phụ thuộc hướng xoay):

```text
# lúc bắt đầu pinch (2 ngón vừa chạm):
focal0_layout = screen_to_layout((p0 + p1) / 2)
doc_focal     = scroll_eff + focal0_layout / total_scale   # điểm tài liệu dưới tâm 2 ngón

# mỗi lần ngón di chuyển:
dist      = hypot(p1 - p0)
focal     = (p0 + p1) / 2
raw       = start_visual * dist / start_dist
visual    = damped_visual_scale(raw, limits, rubber_band_factor)
focal_lay = screen_to_layout(focal)
new_scroll = doc_focal - focal_lay / (page_zoom * visual)   # clamp_scroll(...)
```

Dạng tương đương với công thức trong spec khi `scroll` đo bằng pixel CSS tài
liệu: `doc_focal = (scroll + focal) / old_scale`,
`new_scroll = doc_focal * new_scale - focal`. Việc neo theo **điểm tài liệu
lúc bắt đầu pinch** (thay vì tính lại `doc_focal` theo từng sự kiện ngón) làm
kết quả không trôi khi 2 ngón di chuyển lệch thứ tự (test 1/2/3/14).

Double-tap cũng neo đúng điểm chạm: `doc_focal = doc_focal_from_layout(screen_to_layout(tap))`.

## 2. State machine

```text
                       second finger down
                       (emit SelectionCancelled)
  Idle ──down──▶ OneFingerDrag ───────────────────────▶ Pinching
                   │  │                                    │ up / cancel
                   │  │ 2 tap (<300 ms, <24 px)            ▼
                   │  └──────────────▶ DoubleTapAnimating  SettlingZoom
                   │                        │ ease_out 220ms  │ spring 180ms
                   │                        │ (zoom 2x / 1x)  │ + debounce 120ms
                   ▼                        ▼                 ▼
                  Idle ◀──────────────────────┴─────────────────┘
```

| Trạng thái | Vào khi | Ra khi | Ghi chú |
|---|---|---|---|
| `Idle` | khởi tạo / kết thúc animation | ngón đầu chạm xuống | không có animation, không giữ pointer |
| `OneFingerDrag` | `down` ngón đầu | ngón thứ 2 xuống → `Pinching`; nhấc ngón → tap / double-tap / settle nếu có overscroll; hết overscroll → `Idle` | vượt `single_tap_slop = 12 px` mới thành kéo pan; khi `total_scale > 1` mới bật overscroll đàn hồi |
| `Pinching` | ngón thứ 2 (`id_1`) xuống | bất kỳ ngón nào `up`/`cancel` → `SettlingZoom` | phát `SelectionCancelled`; ngón thứ 3 bị bỏ qua; nếu `!limits.allows_user_zoom()` thì không đổi scale |
| `SettlingZoom` | nhấc ngón sau pinch (rubber-band vượt biên / bị clamp scroll), hoặc nhấc ngón sau khi kéo lố mép | `on_tick(now >= settle_deadline)` → `Idle` + `ZoomSettled { reraster: false }` | phát `SettleStarted { reraster_at_ms, target }`; ngón mới chạm sẽ chốt ngay về `target` rồi sang `OneFingerDrag` |
| `DoubleTapAnimating` | tap thứ 2 hợp lệ trong `OneFingerDrag` | `on_tick(now >= start + 220 ms)` → `Idle` + `ZoomSettled { reraster: true }` | scale nội suy `ease_out_cubic`; `<= 1.2x` → `2.0x`, `> 1.2x` → `1.0x`; chạm mới sẽ chốt ngay về đích |

Lưu ý xung đột:

- **Chọn văn bản:** ngón thứ 2 xuống phát `ZoomOutput::SelectionCancelled`;
  `ZoomController` chuyển ngay `TouchInput::cancel` cho `SelectionController`
  → huỷ `long_press_timer`, kết thúc kéo tay nắm, **không** mở context menu /
  Copy-Paste / toolbar.
- **Double-tap:** `ZoomController::tap_allows_double_tap` chỉ cho phép khi
  điểm chạm nằm trong `content`, không có selection/context menu đang mở,
  không đang kéo handle, và hit-test là `Text` hoặc `None` (không phải link,
  input/textarea/contenteditable, image, user-select:none). Tap bị veto sẽ
  xoá tap chờ trong `DoubleTapDetector`.
- **Kéo pan:** `TouchContext::pan_allowed = false` khi đang kéo tay nắm chọn
  văn bản → gesture đánh dấu `has_moved()` (không thành tap) nhưng không pan.
- **Rubber-band:** vượt `max_scale` → `max + rubber_band(raw - max, max, 0.35)`;
  dưới `min_scale` → `max(MIN_SAFE_SCALE, min - rubber_band(min - raw, min, 0.35))`.
  Nhấc ngón → spring về đúng biên, thời gian chờ re-raster =
  `release + max(settle_ms, reraster_delay_ms)` (= 220 ms khi có spring, 120 ms
  khi không).

## 3. Bố cục module `tools/zoom-rs`

| File | Nội dung |
|---|---|
| `src/viewport_zoom.rs` | `ViewportZoom` (`visual_scale`, `page_zoom`, `scroll`, `overscroll`, `content_size`, `rotation`, `ime_inset`), `total_scale`, `layout_px_size`, `viewport_css_size`, `max_scroll`/`clamp_scroll`, `effective_viewport`, `doc_to_screen` / `screen_to_doc` / `doc_to_screen_rect` / `screen_to_doc_rect` / `visible_doc_rect`, `screen_to_visual` / `visual_to_screen` / `visual_to_doc` / `doc_to_visual`, `visual_viewport_info`, `doc_focal_from_layout`, `zoom_to_visual_scale_about_layout` / `_about_screen`, `fit_width_visual_scale`, `pan_by_screen` (clamp + overscroll đàn hồi), `set_page_zoom_anchored`, `reset_all_anchored`, `set_rotation`; `ZoomLimits`, `rubber_band`, `damped_visual_scale`, `next_page_zoom`, `ZoomCommand`, `MetaViewportPolicy` (parse + `scale_limits(force_enable_zoom)`), `PageZoomMemory`, `VisualViewportInfo` |
| `src/zoom_gesture.rs` | `ZoomGesture` (state machine), `ZoomConfig` (bảng tham số), `ZoomState`, `ZoomOutput`, `ZoomTouch` (đa pointer theo `pointer_id`), `TouchContext`, `DoubleTapDetector`, `ease_out_cubic`, hằng số `DOUBLE_TAP_MS` 300, `DOUBLE_TAP_SLOP` 24, `SINGLE_TAP_SLOP` 12, `TAP_MAX_MS` 350, `DOUBLE_TAP_ANIM_MS` 220, `SETTLE_MS` 180, `RERASTER_DELAY_MS` 120 |
| `src/tile_invalidate.rs` | `TileInvalidator` (debounce re-raster, huỷ khi có touch mới, đếm `generation`), `TileConfig`, `TileId`, `RerasterTarget`, `RerasterRequest` (`tile_doc_rect`, `covered_doc_rect`, `covers_visible`), `RerasterReason`, `tiles_for_doc_rect`, `tile_doc_rect`, `TILE_SIZE_PX = 256` |
| `src/gecko.rs` | Adapter Gecko L1/L2: `GeckoZoomState::parse` (giao thức dòng `ok/meta/vv_*/layout_*/scroll_*/dpr`), `meta_policy()`, `sync_from_engine(&mut ViewportZoom)`, `js_read_zoom_state`, `js_apply_page_zoom`, `js_reset_page_zoom`, `js_force_enable_zoom`, `js_scroll_to`, `js_string_literal` |
| `src/lib.rs` | Re-export + `ZoomController` — facade nối `ViewportZoom`, `ZoomGesture`, `TileInvalidator`, `SelectionController` và `PageZoomMemory`: `on_touch`, `on_tick`, `effective_viewport`, `state`, `set_rotation`, `apply_meta_viewport`, `set_force_enable_zoom`, `tap_allows_double_tap`, `set_page_zoom`, `apply_zoom_command`, `restore_page_zoom` |
| `tests/zoom_tests.rs` | 23 test tích hợp theo ma trận §6 |

## 4. Bảng thông số mặc định

| Tham số | Hằng số | Mặc định | Ý nghĩa |
|---|---|---|---|
| `min_scale` | `MIN_VISUAL_SCALE` | `0.5` | Zoom nhỏ nhất (50 %); kéo nhỏ hơn bị rubber-band |
| `max_scale` | `MAX_VISUAL_SCALE` | `4.0` | Zoom lớn nhất (400 %); kéo lớn hơn bị rubber-band |
| `double_tap_ms` | `DOUBLE_TAP_MS` | `300` ms | Khoảng cách tối đa giữa 2 lần tap |
| `double_tap_slop` | `DOUBLE_TAP_SLOP` | `24` px | Lệch vị trí tối đa giữa 2 tap |
| `reraster_delay_ms` | `RERASTER_DELAY_MS` | `120` ms | Debounce trước khi re-raster tile sau khi zoom dừng |
| `rubber_band_factor` | `RUBBER_BAND_FACTOR` | `0.35` | Độ cứng đàn hồi (overshoot + overscroll) |
| `double_tap_zoom` | `DOUBLE_TAP_ZOOM` | `2.0` | Tỉ lệ đích khi double-tap từ `<= 1.2x` |
| `double_tap_reset_threshold` | `DOUBLE_TAP_RESET_THRESHOLD` | `1.2` | Trên ngưỡng này double-tap → `1.0x` |
| `double_tap_anim_ms` | `DOUBLE_TAP_ANIM_MS` | `220` ms | Thời gian animation `ease_out_cubic` của double-tap |
| `settle_ms` | `SETTLE_MS` | `180` ms | Thời gian spring-back rubber-band / overscroll |
| `single_tap_slop` | `SINGLE_TAP_SLOP` | `12` px | Ngưỡng phân biệt tap và kéo |
| `tap_max_ms` | `TAP_MAX_MS` | `350` ms | Giữ lâu hơn không tính là tap (nhường long-press chọn chữ) |
| `PAGE_ZOOM_LEVELS` | — | `[0.75, 1.0, 1.25, 1.5]` | Các mức layout / page zoom |
| `TILE_SIZE_PX` | `TILE_SIZE_PX` | `256` px | Cạnh tile raster (pixel màn hình) |

`ZoomConfig::default()` mang đúng bảng trên; `ZoomConfig::normalized()` chặn
giá trị không hợp lệ (NaN, âm, `max < min`).

## 5. Tile invalidation (chống nhòe)

- Trong lúc `Pinching` và `DoubleTapAnimating`: **không** yêu cầu tile mới —
  compositor tiếp tục dùng texture cũ + GPU transform (`ZoomOutput::ZoomChanged`
  chỉ báo scale/scroll). Nhờ vậy pinch giữ 60 FPS.
- Khi nhấc ngón: `SettleStarted { reraster_at_ms, target }` cho caller biết
  mốc chính xác cần raster lại (đã gồm cả thời gian spring nếu có), target là
  trạng thái `ViewportZoom` cuối đã clamp.
- `TileInvalidator::schedule_at` / `schedule_with_delay` (mặc định
  `reraster_delay_ms = 120`) → `poll(now)` phát đúng **một**
  `RerasterRequest { generation, reason, scale, doc_rect, tiles, tile_doc_size }`
  khi tới hạn; `tiles` phủ `doc_rect = visible_doc_rect()` tại scale đích,
  kích thước tile tài liệu = `tile_size_px / scale`, lưới neo tại gốc tài liệu
  `(0,0)` và bỏ qua tile chỉ số âm; `max_tiles = 64` chặn trường hợp scale quá
  nhỏ.
- Chạm mới trong lúc chờ (quick re-pinch) → `tiles.cancel()` huỷ mốc cũ; lần
  phát kế tiếp tăng `generation`.
- Double-tap kết thúc → `ZoomSettled { reraster: true }` → schedule sau 120 ms.

## 6. Ma trận kiểm thử (`cargo test` — 27 pass)

| # | Test | Kịch bản |
|---|---|---|
| 1 | `pinch_two_fingers_at_bottom_right_keeps_content_under_fingers` | Pinch 2 ngón tại góc dưới-phải → điểm tài liệu dưới tâm 2 ngón giữ nguyên (`scale 2.0`, `scroll = (1500, 3876)`); ngón thứ 3 bị bỏ qua; nhấc ngón → `SettlingZoom` → `Idle` + 1 `Reraster` generation 1 |
| 2 | `pinch_at_bottom_right_edge_when_scrolled_to_end_stays_anchored` | Pinch sát mép khi đang cuộn cuối trang (`scroll = max_scroll`) → vẫn neo đúng, clamp về `(3450, 7084)` |
| 3 | `pinch_while_selecting_cancels_long_press_without_copy_paste_menu` | Ngón 1 giữ 420 ms đang chờ chọn chữ → ngón 2 chạm ở 1350 ms → `Pinching` + `SelectionCancelled`, `pending_deadline = None`, hết 1500 ms không selection/context menu/toolbar/handle |
| 4 | `pinch_during_handle_drag_cancels_drag_without_menu` | Đang kéo tay nắm End → ngón 2 chạm → huỷ kéo (`dragging_handle = None`), không menu, vẫn giữ selection + toolbar sau settle |
| 5 | `double_tap_zooms_to_2x_and_tap_again_returns_to_1x` | Double-tap → `2.0x` (animation 220 ms, neo tại điểm tap), tap đôi lần nữa → `1.0x`; tap cách 400 ms hoặc lệch 30 px không zoom |
| 6 | `double_tap_detector_boundaries_and_veto` | Đúng 300 ms / 24 px → nhận; 301 ms → không; tap bị veto xoá tap chờ |
| 7 | `double_tap_is_vetoed_on_controls_and_while_selecting` | `<input>` veto, vùng trống cho phép; đang có selection thì double-tap không zoom |
| 8 | `double_tap_fit_width_helper` | `fit_width_visual_scale` (fit đoạn/node theo bề rộng) + clamp |
| 9 | `selection_at_200_percent_long_press_and_handle_drag_highlights_exact_line` | Ở 200 %: nhấn giữ chọn "chào", highlight `(280,428,240,120)`; kéo tay nắm → "chào thế giới", highlight `(280,428,780,120)` khớp dòng chữ; toolbar nằm trong content |
| 10 | `rotation_at_150_percent_reclamps_without_gaps_or_out_of_bounds` | 150 % xoay dọc ↔ ngang: không khoảng đen, scroll clamp, tâm tài liệu giữ nguyên theo trục, `doc_to_screen` khớp `Viewport` |
| 11 | `rotation_clamps_scale_and_small_content_never_scrolls_negative` | Scale vượt biên bị kẹp khi xoay; nội dung nhỏ hơn viewport → scroll luôn 0; overscroll bị xoá khi xoay |
| 12 | `panning_clamps_to_bounds_and_elastic_overscroll_springs_back` | Kéo pan khi zoom 2× clamp đúng `[0, max]`; kéo lố mép → overscroll đàn hồi < raw rồi spring về 0; ở 1× clamp cứng không overscroll |
| 13 | `panning_respects_pan_allowed_false_during_selection` | `pan_allowed = false`: không pan, `has_moved() = true`, nhấc ngón không thành tap |
| 14 | `pinch_beyond_max_scale_is_rubber_banded_and_springs_back_on_release` | Pinch vượt 4× → rubber-band `4 + rubber_band(6,4,0.35)`; nhấc ngón → spring về đúng 4.0, re-raster ở 280 ms, neo điểm tâm |
| 15 | `pinch_below_min_scale_is_rubber_banded_and_springs_back` | Pinch dưới 0.5× → rubber-band, spring về 0.5, scroll không âm |
| 16 | `tiles_are_not_rerastered_during_pinch_and_re_raster_after_settle` | Không có `Reraster` trong lúc pinch / trước hạn; đúng 120 ms sau release → 1 request phủ vùng nhìn thấy, tile nằm trong `doc_rect`, kích thước `256/scale` |
| 17 | `quick_repinch_cancels_pending_tile_reraster_and_bumps_generation` | Chạm mới trước hạn re-raster → huỷ pending; pinch kế tiếp phát generation 1 |
| 18 | `tile_grid_math_and_caps` | Lưới tile 5×8 = 40, `tile_doc_rect`, biên chính xác, `max_tiles` cap, rect rỗng |
| 19 | `zoom_commands_step_page_zoom_and_remember_per_domain` | `ZoomIn/ZoomOut/Reset` qua 75/100/125/150 %, fit width (`content.w = 1080/zoom`), nhớ theo domain (chuẩn hoá hoa/thường, bỏ dấu chấm cuối), tắt memory thì không nhớ |
| 20 | `meta_viewport_policy_and_force_enable_zoom` | `user-scalable=no` khoá scale; Force Enable Zoom mở khoá 0.5..4.0; `minimum/maximum-scale` kẹp trong 0.5..4.0; controller tôn trọng policy |
| 21 | `viewport_zoom_rotation_and_page_zoom_clamp_to_config_limits` | `ZoomLimits` tuỳ biến, damped scale, tính đơn điệu/bị chặn của `rubber_band`, bảng `ZoomConfig::default()` |
| 22 | `coordinate_spaces_are_consistent_for_all_rotations_and_scales` | 4 góc xoay × `page_zoom 1.25` × `visual_scale 1.5` × overscroll: `doc_to_screen` ↔ `screen_to_doc` trùng `Viewport`, rect, visual space, zoom tại tâm giữ điểm cố định |
| 23 | `state_machine_reports_expected_transitions` | Chuỗi trạng thái pinch `[OneFingerDrag, Pinching, SettlingZoom, Idle]` và double-tap `[OneFingerDrag, Idle, OneFingerDrag, DoubleTapAnimating]` → `Idle` |
| — | `gecko::tests::*` (4 unit) | Parse giao thức dòng đầy đủ/lỗi/mặc định, `sync_from_engine` + clamp, nhúng tham số an toàn (NaN, số âm, escape literal) |

## 7. Adapter Gecko (L1 / L2)

`src/gecko.rs` giao tiếp qua Marionette `eval_content` (cùng cơ chế với
`nova-selection::gecko`): script trả về giao thức dòng `key=value`.

- `js_read_zoom_state()` → `GeckoZoomState::parse(body)` lấy `meta`,
  `visualViewport.scale/pageLeft/pageTop/width/height`, `clientWidth/Height`,
  `scrollWidth/Height`, `devicePixelRatio`.
- `GeckoZoomState::meta_policy()` → `MetaViewportPolicy` để tính `ZoomLimits`
  (tôn trọng `<meta name="viewport">`, trừ khi bật Force Enable Zoom).
- `GeckoZoomState::sync_from_engine(&mut zoom)` đồng bộ offset/scale/kích
  thước engine về mô hình (clamp scroll).
- `js_apply_page_zoom(z)` / `js_reset_page_zoom()`: fallback CSS `zoom` trên
  `<html>` cho L1 (L2 nên dùng API page-zoom của GeckoView).
- `js_force_enable_zoom(true|false)`: lưu `content` gốc vào
  `data-nova-orig`, bỏ `user-scalable` / `minimum-scale` / `maximum-scale`
  khi bật, khôi phục khi tắt; trang không có meta thì thêm
  `width=device-width, initial-scale=1`.
- `js_scroll_to(x, y)` để engine cuộn layout viewport.

Cả 6 script đã được sinh thử và `node --check` **OK 6/6**.

## 8. Tích hợp `firefox-ui` và trạng thái triển khai

- `tools/firefox-rs/Cargo.toml` thêm `nova-zoom = { path = "../zoom-rs" }`.
- `tools/firefox-rs/src/lib.rs` thêm `MainWindow::zoom_selftest()` và lệnh
  debug `zoomselftest` → log `dbg zoomselftest=[pinch … dt … sel … rot … cfg … => PASS]`
  khi ghi `/opt/state/novabrowser-gecko/dbg.cmd`.
  - Self-test kiểm: pinch góc dưới-phải (`scale=2.00`, `anchor_err=0.000`,
    `reraster=1`), double-tap `2x → 1x`, selection ở 200 % (`[chào]`,
    `hl=280,428 240x120`), xoay ở 150 % (`vis=560,2080 1040x480`,
    `scroll=560,2080`) và bảng `ZoomConfig::default()`.
- `cargo check --release --target aarch64-unknown-linux-musl` cho `firefox-ui`:
  **OK**; `cargo build --release --target aarch64-unknown-linux-musl` cho
  `nova-zoom`: **OK**.
- **Đã deploy và chạy trên máy thật (2026-12-22).** Initramfs không có
  `chroot(1)` nên thêm `tools/chrootx.c` (chroot + `mkdir -p` + execv, build
  static aarch64) để chạy clang trong `/opt/geckoroot`; upload
  `libfirefox_ui.a` đã strip (10,1 MB → 4,6 MB) rồi link `firefox-ui`. Chạy
  Xvfb :99 trong chroot + `firefox-ui`, ghi `zoomselftest` vào
  `/opt/state/novabrowser-gecko/dbg.cmd`; log
  `/opt/state/novabrowser-gecko/browser.log`:
  `dbg zoomselftest=[pinch scale=2.00 anchor_err=0.000 reraster=1 | dt 2x=2.00
  back=1.00 | sel=[chào] hl=280,428 240x120 | rot vis=560,2080 1040x480
  scroll=560,2080 | cfg=true => PASS]`.
  `cargo test` cho `nova-zoom`: **27 test pass** (23 integration + 4 unit).
- **Việc còn lại khi nối UI thật:** `nova-touch` phát đủ `pointer_id` cho đa
  điểm chạm (2 ngón), `firefox-ui` đưa `ZoomTouch` vào `ZoomController::on_touch`
  theo từng frame, dùng `effective_viewport()` cho hit-test/selection, vẽ
  overlay + toolbar từ selection, áp `RerasterRequest` vào pipeline tile/vẽ,
  và gọi `gecko.rs` cho `page_zoom` / Force Enable Zoom. Nút `Zoom +`,
  `Zoom -`, `Reset (100%)` gọi `apply_zoom_command`; khi mở trang gọi
  `restore_page_zoom(domain)`.
- Chưa commit/push.
