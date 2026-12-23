# Chọn văn bản bằng nhấn giữ & Copy/Paste cho tầng trình duyệt

> Crate độc lập: `tools/selection-rs` (`nova-selection` 0.1.0, edition 2021,
> **không phụ thuộc crate ngoài**, lib `nova_selection`).
> Kiểm thử: `cargo test` trong `tools/selection-rs` — **48 test** (42 tích hợp
> + 6 đơn vị trong `src/gecko.rs`).
> Liên quan: [`clipboard.md`](clipboard.md), [`gesture.md`](gesture.md),
> [`scrolling.md`](scrolling.md), [`GECKO_BROWSER_ROADMAP.md`](GECKO_BROWSER_ROADMAP.md).

Tài liệu này mô tả thiết kế và mã nguồn của cơ chế nhấn giữ (long-press) để
chọn văn bản, kéo tay nắm, thanh nổi Copy/Cut/Paste/Select All và clipboard an
toàn cho trình duyệt web LinuxViolet. Module chạy độc lập (test host, dùng
được cho kịch bản C benchmark `tools/browser`) và có adapter Gecko cho giai
đoạn L1/L2 (`tools/firefox-rs`).

---

## 1. Sơ đồ luồng

```
 TouchEvent (nova-touch evdev | xdotool | harness headless)
   │  down / move / up / cancel + time_ms + toạ độ màn hình
   ▼
┌──────────────────────────────┐
│ GestureRecognizer            │  long_press_timer 350–500 ms (mặc định 420)
│ src/gesture.rs               │  vượt touch_slop 12 px → LongPressCancelled
└──────┬───────────────────────┘
       │ down → LongPressPending{deadline}
       │ on_tick(now >= deadline) / release khi đã giữ đủ lâu
       ▼
┌──────────────────────────────┐        ┌───────────────────────────────┐
│ hit_test_document(doc, vp,   │───────▶│ Target Resolver               │
│                  screen_pt)  │        │ Text / Editable(input,        │
│ src/hittest.rs               │        │ textarea, contenteditable) /   │
│ Viewport: scroll, zoom,      │        │ Link(+text/ảnh) / Image /     │
│ rotation, iframe lồng nhau   │        │ UserSelectNone / None         │
└──────┬───────────────────────┘        └──────┬────────────────────────┘
       │ TextPosition (node + byte offset)      │ link / image
       │ word_range_at()                        ▼
       │                                 ┌───────────────────────────────┐
       │                                 │ ContextMenu (link/ảnh)       │
       │                                 │ "Mở liên kết", "Chọn văn bản" │
       │                                 └──────────────┬────────────────┘
       ▼                                                │ chọn "Chọn văn bản"
┌──────────────────────────────┐                        │
│ DocumentSelectionState       │◀───────────────────────┘
│ anchor / focus               │  kéo finger sau long-press → extend_to()
│ src/selection.rs             │  kéo tay nắm → drag_handle_to() (tự lật
│ normalized() → start..=end   │  Start↔End khi vượt qua nhau)
└──────┬───────────────────────┘
       │ start..end (đã chuẩn hoá)
       ├──────────────────────────────▶ HighlightRects (mỗi LineBox 1 rect,
       │                                 cắt theo content ∩ viewport iframe)
       │                                 + Handles (Start/End, kèm stem)
       │                                        │
       │                                        ▼
       │                                ┌───────────────────────────────┐
       │                                │ build_overlay()  src/overlay.rs│
       │                                │ ToolbarAnchor + place_toolbar()│
       │                                │ (Above/Below, né mép + IME)    │
       │                                └───────────────┬───────────────┘
       │                                                ▼
       │                                    Compositor / native UI vẽ
       ▼
┌──────────────────────────────┐
│ ClipboardService<P>          │  Copy/Cut/Paste/Select All
│ src/clipboard.rs             │  ── người dùng bấm nút / phím tắt ──▶
│ ClipboardProvider trait      │
└──────┬───────────────────────┘
       ├── OsClipboard ──▶ /opt/state/clipboard.d (cùng định dạng
       │                    nova-clipboard.c: index + payload + legacy)
       └── MemoryClipboard (test / harness)
```

## 2. Bố cục module `tools/selection-rs`

| File | Nội dung |
|---|---|
| `src/geom.rs` | `Point`, `Size`, `Rect` (half-open, intersect, inflate, inset, clamp), `Affine` (biến đổi affine 2D + nghịch đảo, `apply_rect`) |
| `src/viewport.rs` | `Viewport` (content rect, scroll, `page_scale`, `Rotation` 0/90/180/270, `ime_inset`), `doc_to_screen` / `screen_to_doc` / `doc_to_screen_affine`, `usable_rect()` |
| `src/dom.rs` | Mô hình DOM tối giản: `Document`, `Node`, `ElementData` (link, image, input/textarea/contenteditable, `user_select_none`), `TextData` + `LineBox` (wrap nhiều dòng, `byte_of_x`), `Frame` (iframe lồng nhau: rect, scroll, scale, `to_top`), `replace_range` |
| `src/hittest.rs` | `HitTestResult`, `HitTestKind`, `hit_test_document` — duyệt chuỗi frame sâu nhất → gốc, text node theo thứ tự ngược |
| `src/selection.rs` | `DocumentSelectionState`, `word_bounds` (Unicode + dấu kết hợp tiếng Việt), `highlight_rects`, `handles`, `handle_at`, `drag_handle_to` (đổi đầu khi vượt), `auto_scroll_delta` |
| `src/toolbar.rs` | `ToolbarAction` (Sao chép/Cắt/Dán/Chọn tất cả), `ToolbarActions::for_state`, `ToolbarSpec`, `ToolbarAnchor`, `place_toolbar` |
| `src/clipboard.rs` | `ClipboardProvider`, `MemoryClipboard`, `OsClipboard`, `ClipboardService<P>`, `PasteGrant`, `sanitize_paste`, `paste_text_into`, `cut_selection`, `truncate_utf8` |
| `src/gesture.rs` | `GestureRecognizer` (state machine), `GestureConfig`, `TouchInput`, `GestureOutput`, `ContextMenu`, `HapticKind` |
| `src/overlay.rs` | `OverlayParams`, `SelectionOverlay`, `build_overlay`, `toolbar_action_at`, `selection_bbox` |
| `src/controller.rs` | `SelectionController` — facade nối gesture + selection + overlay + clipboard, `on_scroll`, auto-scroll trong `on_touch`/`on_tick` |
| `src/gecko.rs` | Adapter Gecko L1/L2: sinh script JS chạy qua Marionette `eval_content`, parser giao thức dòng (`parse_hit`, `parse_selection_info`), ánh xạ toạ độ |
| `tests/selection_tests.rs` | 42 test tích hợp theo kịch bản §8 |

## 3. Mẫu mã Rust (API chính)

### 3.1 `DocumentSelectionState`

```rust
pub struct DocumentSelectionState {
    anchor: Option<TextPosition>,
    focus: Option<TextPosition>,
    dragging: Option<HandleKind>,      // Start | End đang kéo
    pub dragging_active: bool,
    last_pointer: Option<Point>,
    pub auto_scroll_velocity: f32,     // px/s màn hình, dương = xuống
}

impl DocumentSelectionState {
    pub fn set_range(&mut self, anchor: TextPosition, focus: TextPosition);
    pub fn set_caret(&mut self, pos: TextPosition);
    pub fn normalized(&self, doc: &Document) -> Option<(TextPosition, TextPosition)>;
    pub fn select_word_at(&mut self, doc: &Document, pos: TextPosition) -> Option<TextRange>;
    pub fn select_all(&mut self, doc: &Document) -> Option<TextRange>;
    pub fn select_all_in_host(&mut self, doc: &Document, host: NodeId) -> Option<TextRange>;
    pub fn extend_to(&mut self, doc: &Document, pos: TextPosition) -> bool;
    pub fn selected_text(&self, doc: &Document) -> String;
    pub fn is_editable_selection(&self, doc: &Document) -> Option<EditKind>;
    pub fn highlight_rects(&self, doc: &Document, vp: &Viewport) -> Vec<HighlightRect>;
    pub fn handles(&self, doc: &Document, vp: &Viewport, spec: &HandleSpec)
        -> Option<(HandleGeometry, HandleGeometry)>;
    pub fn handle_at(&self, doc: &Document, vp: &Viewport, spec: &HandleSpec,
        screen: Point) -> Option<HandleKind>;
    pub fn drag_handle_to(&mut self, doc: &Document, vp: &Viewport, screen: Point) -> bool;
    pub fn auto_scroll_delta(&mut self, vp: &Viewport, pointer: Point, dt_s: f32) -> Point;
}
```

- `anchor`/`focus` lưu thô; mọi thao tác (tô sáng, copy, cut) dùng
  `normalized()` → `start..=end`, nên kéo vượt qua nhau không bao giờ tạo
  range đảo.
- `TextPosition { node: NodeId, offset: usize }` — `offset` là **byte offset
  UTF-8** (dấu tiếng Việt nhiều byte như `ế`, `ớ`, `ạ` = 3 byte).
- `word_bounds` chỉ chọn khi ký tự tại vị trí là ký tự từ
  (`char::is_alphanumeric` + `_` + dấu kết hợp `U+0300..`); khoảng trắng/dấu
  câu trả về `None` (nhấn giữ trên khoảng trắng không tạo selection, không
  rung, vẫn nuốt cú chạm để không click nhầm).

### 3.2 `HitTestResult`

```rust
pub enum HitTestKind {
    Text { position: TextPosition },
    Editable { position: TextPosition, kind: EditKind },
    Link { href: String, text: Option<TextPosition>, image: Option<ImageRef> },
    Image(ImageRef),
    UserSelectNone,
    None,
}

pub struct HitTestResult {
    pub kind: HitTestKind,
    pub node: NodeId,
    pub frame: FrameId,
    pub doc_point: Point,      // toạ độ tài liệu (đã trừ scroll/zoom/rotation)
    pub local_point: Point,    // toạ độ trong frame (tính cả scroll/scale iframe)
    pub screen_point: Point,
    pub word: Option<TextRange>,
}
```

- `hit_test_document(doc, viewport, screen_point)` nhận **toạ độ màn hình**,
  tự nghịch đảo viewport (scroll, `page_scale`, rotation, iframe lồng nhau
  với `to_top`/`to_top_inv`).
- Link chứa ảnh → `Link { href, image: Some(..), text: None }`; ảnh đứng riêng
  → `Image`; ảnh/khung `user-select:none` không cho chọn văn bản.
- `HitTestResult::position()` trả `TextPosition` cho cả `Text`, `Editable` và
  `Link` có text.

### 3.3 `ToolbarAnchor`

```rust
pub struct ToolbarAnchor {
    pub rect: Rect,                 // rect màn hình sau khi kẹp
    pub arrow_x: f32,               // mũi tên (giữa selection, kẹp trong toolbar)
    pub placement: ToolbarPlacement,// Above | Below
    pub anchor_y: f32,              // mép selection neo toolbar
}

pub fn place_toolbar(vp: &Viewport, selection_bbox: Rect, n_items: usize,
    spec: &ToolbarSpec) -> Option<ToolbarAnchor>;
```

`place_toolbar` ưu tiên phía trên selection; nếu không đủ chỗ phía trên thì
chọn phía dưới; sau đó kẹp `y` và `x` vào vùng dùng được
`viewport.usable_rect()` = content − `ime_inset` (bàn phím ảo). Không đủ chỗ
(`inner_w < w` hoặc `inner_h < h`) → `None` (không vẽ toolbar). `arrow_x` luôn
cách hai đầu toolbar ít nhất `arrow_pad`.

### 3.4 `ClipboardProvider` và `ClipboardService`

```rust
pub trait ClipboardProvider {
    fn read_text(&mut self) -> Option<String>;
    fn write_text(&mut self, text: &str) -> Result<(), ClipboardError>;
    fn has_text(&mut self) -> bool;
}

pub struct ClipboardService<P: ClipboardProvider> { /* provider + grants */ }

impl<P: ClipboardProvider> ClipboardService<P> {
    pub fn user_copy(&mut self, text: &str) -> Result<usize, ClipboardError>;
    pub fn user_copy_selection(&mut self, doc: &Document, sel: &DocumentSelectionState)
        -> Result<Option<String>, ClipboardError>;
    pub fn user_cut_selection(&mut self, doc: &mut Document, sel: &mut DocumentSelectionState)
        -> Result<Option<String>, ClipboardError>;
    pub fn user_paste_into(&mut self, doc: &mut Document, sel: &mut DocumentSelectionState,
        now_ms: u64) -> Result<PasteOutcome, ClipboardError>;
    pub fn issue_paste_grant(&mut self, now_ms: u64) -> PasteGrant;
    pub fn script_read_text(&mut self, grant: Option<PasteGrant>, now_ms: u64)
        -> Result<String, ClipboardError>;
    pub fn script_write_text(&mut self, _text: &str) -> Result<(), ClipboardError>;
}
```

`OsClipboard` đọc/ghi đúng kho của `tools/ui-kit/nova-clipboard.c`
(`/opt/state/clipboard.d/index` dòng `<seq>\t<kind>\t<label>`, payload
`<seq>.txt`/`<seq>.paths`, file legacy `/opt/state/clipboard`, kind TEXT=1,
tối đa 24 mục, văn bản ≤ 256 KiB, chống trùng, `NOVA_STATE_DIR` override).

## 4. Quy tắc Gesture & Target Resolver

| Sự kiện / mục tiêu | Hành vi |
|---|---|
| `ACTION_DOWN` trên tay nắm | Bắt đầu kéo tay nắm ngay (không chờ timer), toolbar ẩn |
| `ACTION_DOWN` chỗ khác | Hẹn giờ long-press 350–500 ms (mặc định **420 ms**), phát `LongPressPending{deadline}` |
| `MOVE` > `touch_slop` (**12 px**) trước hạn | Huỷ timer, `LongPressCancelled`, nhường cử chỉ cuộn |
| Hết giờ, mục tiêu `Text` / `Editable` | Chọn từ tại vị trí (word boundary), `Haptic{Light}` (1 tick nhẹ), `SelectionChanged{toolbar_visible:false}` |
| Hết giờ trên khoảng trắng / dấu câu | Xoá selection, không rung, nuốt cú chạm |
| Hết giờ trên `Link` | `ContextMenuRequested` (mở liên kết / sao chép liên kết / **Chọn văn bản** nếu có text) |
| Hết giờ trên `Image` hoặc link bọc ảnh | `ContextMenuRequested` (mở ảnh / lưu ảnh / sao chép địa chỉ, không có chọn văn bản) |
| Hết giờ trên `user-select:none` | Không chọn, không rung, nuốt cú chạm (không phát `Tap`) |
| Nhấc tay trước hạn (< 420 ms) | `Tap{screen, doc}` (giữ nguyên luồng click/link hiện có) |
| Nhấc tay sau hạn (không có tick) | Vẫn kích hoạt long-press trên release và nuốt `Tap` |
| Kéo finger sau long-press trên text | Mở rộng selection theo vị trí mới (`extend_to`), toolbar ẩn |
| Kéo tay nắm vượt qua tay nắm kia | Range luôn chuẩn hoá; đầu đang kéo **lật** Start↔End để tay nắm dưới ngón tay tiếp tục kéo |
| Ngón tay vào dải mép (64 px trên/dưới) | Auto-scroll có ramp; rời dải → giảm tốc về 0; toolbar ẩn khi cuộn |
| Cuộn trang (`on_scroll`) | Ẩn toolbar cho tới khi ngừng cuộn ≥ `SCROLL_IDLE_MS` (180 ms) |

## 5. Thông số mặc định

| Thành phần | Hằng / trường | Giá trị |
|---|---|---|
| Long press | `LONG_PRESS_MIN_MS..LONG_PRESS_MAX_MS`, mặc định `GestureConfig.long_press_ms` | 350..=500, mặc định 420 ms |
| Touch slop | `GestureConfig.slop` | 12 px |
| Tay nắm | `HandleSpec { radius, stem, touch_pad }` | 18, 22, 18 px (vùng chạm bán kính 36 px) |
| Toolbar | `ToolbarSpec { item_w, height, pad_x, gap, margin, min_width, arrow_pad }` | 140, 96, 18, 34, 12, 160, 28 px |
| Bề rộng toolbar | `width_for(n) = max(n*140 + 36, 160)` | 2 nút 316, 3 nút 456, 4 nút 596 px |
| Auto-scroll | `AUTO_SCROLL_EDGE`, `MIN`, `MAX` | 64 px, 60 px/s, 1400 px/s (ramp bậc 1.5 theo độ sâu mép, làm mượt `1 − exp(−12·dt)`, dừng khi < 3 px/s) |
| Ẩn toolbar khi cuộn | `SCROLL_IDLE_MS` | 180 ms |
| Clipboard | `CLIPBOARD_TEXT_MAX`, `CLIPBOARD_HISTORY_MAX`, legacy max | 256 KiB, 24 mục, 64 KiB |
| Cấp quyền dán cho script | `PASTE_GRANT_TTL_MS` | 5000 ms, dùng **một lần** |

## 6. Nút hành động & bảo mật clipboard

| Trạng thái | Copy | Cut | Paste | Select All |
|---|---|---|---|---|
| Có selection, không editable | ✓ | – | – | ✓ |
| Có selection, trong editable | ✓ | ✓ | ✓ nếu clipboard có chữ | ✓ |
| Không selection, con trỏ trong editable | – | – | ✓ nếu clipboard có chữ | ✓ |
| Không selection, ngoài editable | – | – | – | ✓ |

- **Trang web không đọc được clipboard:** mọi hàm `script_read_text` cần
  `PasteGrant` do `ClipboardService` cấp khi người dùng thao tác dán; grant
  hết hạn sau 5 s và bị tiêu thụ sau lần đọc đầu tiên. Grant giả/hết hạn/đã
  dùng → `ClipboardError::Denied`. Script luôn bị từ chối ghi
  (`script_write_text` → `Denied`). Các script Gecko ở `src/gecko.rs` không
  tham chiếu `navigator.clipboard` hay `execCommand('paste')`.
- **Làm sạch khi dán** (`sanitize_paste(text, multiline)`):
  CRLF/CR → LF; tab → space; bỏ ZWSP/ZWNJ/BOM, ký tự điều khiển C0/C1 (trừ
  newline khi multi-line); input một dòng biến newline thành space và `trim`.
  Giữ nguyên tiếng Việt UTF-8.
- **Cut:** chỉ thực hiện khi selection nằm trọn trong một editable; ghi
  clipboard trước, thành công mới xoá khỏi tài liệu (nếu ghi lỗi tài liệu
  không đổi).
- **Copy:** cắt tối đa 256 KiB trên biên ký tự UTF-8 (không cắt giữa dấu
  tiếng Việt); văn bản rỗng → `ClipboardError::Empty`.

## 7. Tích hợp tầng trình duyệt

### 7.1 Giai đoạn L1/L2 — Gecko (Firefox ESR qua Marionette)

`src/gecko.rs` là hợp đồng adapter: tầng native Rust (hoặc harness) gọi các
script JS trong **content document** qua Marionette `eval_content` của
`firefox-ui` (`Marionette::eval_content`), nhận lại giao thức dòng:

```rust
use nova_selection::gecko::*;

// Toạ độ ngón tay màn hình → toạ độ CSS trong content (đã trừ chrome/zoom/xoay/scroll)
let pt = screen_to_page_css(&viewport, touch_screen);
let hit = parse_hit(&mar.eval_content(&js_hit_test(pt.x, pt.y))?);

match hit.target {
    GeckoTarget::Text | GeckoTarget::Editable => {
        // long-press đủ 420 ms: chọn từ + lấy snapshot rect/text
        let info = parse_selection_info(&mar.eval_content(&js_select_word(pt.x, pt.y))?);
        // info.rects: toạ độ CSS trang → màn hình cho overlay
        let screen_rects: Vec<Rect> = info.rects.iter()
            .map(|r| page_css_rect_to_screen(&viewport, *r)).collect();
    }
    GeckoTarget::Link | GeckoTarget::Image => {
        // mở context menu native (firefox-ui vẽ), nút "Chọn văn bản" gọi js_select_word
    }
    GeckoTarget::UserSelectNone => { /* nuốt chạm, không chọn */ }
    GeckoTarget::None => {}
}

// Kéo tay nắm / kéo sau long-press: neo tại điểm long-press ban đầu (page CSS)
let info = parse_selection_info(&mar.eval_content(&js_select_extend(anchor_pt, pt.x, pt.y))?);
// Copy: đọc info.text từ snapshot → ClipboardService::user_copy (OS clipboard)
// Paste: sanitize_paste(os_text, multiline) → js_replace_selection(text)
```

Hàm sinh script: `js_hit_test`, `js_select_word`, `js_select_extend`,
`js_selection_info`, `js_select_all(editable_only)`,
`js_replace_selection(text)`, `js_delete_selection`. Tất cả bọc IIFE, đã kiểm
cú pháp bằng `node --check` (8 script). Đặc điểm:

- `probePoint` đệ quy vào **iframe cùng origin** tối đa 4 tầng (cộng offset
  `getBoundingClientRect + clientLeft/Top`); iframe khác origin dừng ở thẻ
  `<iframe>` (giới hạn đã biết; L2 có thể mở rộng bằng
  `marionette:switchToFrame`).
- `wordBounds` dùng regex Unicode `[\p{L}\p{N}\p{M}_]` → dấu tiếng Việt viết
  tách (`e` + `\u0302` + `\u0301`) vẫn nằm trong cùng từ; offset trong JS là
  UTF-16 (giao thức ghi rõ `pos`, `word` là UTF-16).
- `selectionInfo` xuất mỗi dòng `rect=x,y,w,h` (page CSS px, đã cộng offset
  iframe nếu có); với `<input>/<textarea>` lấy `selectionStart/End` và ước
  lượng rect bằng `canvas.measureText` (một dòng, chưa xử lý cuộn ngang nhiều
  dòng như contenteditable).
- Toạ độ: `screen_to_page_css` trừ scroll; `page_css_rect_to_screen` cộng lại
  scroll rồi áp `Viewport.doc_to_screen_rect` (zoom 150 %, xoay ngang
  Deg90/180/270 đều đúng).

**Đã nối vào `firefox-ui` + `nova-touch` (2026-12-22):**

- `tools/display-bridge/phone/nova_touch.c`: vùng content long-press **420 ms**,
  slop **12 px**; gửi X11 ClientMessage `NOVA_SELECTION` lên root (phase 1
  longpress, 2 move, 3 up), huỷ scroll/tap khi đang chọn, kéo ngón sau
  long-press gửi phase 2 để Gecko mở rộng selection.
- `tools/firefox-rs/native/ffx.c`: thêm cửa sổ overlay 8 = selection toolbar,
  9/10 = start/end handle; `ffx_move`, `ffx_shape_round`, và phân phối
  `NOVA_SELECTION` thành `FfxEv.type=6`.
- `tools/firefox-rs/src/lib.rs`: `selection_touch()` gọi `js_select_word` /
  `js_select_extend` / `js_select_all` qua Marionette; đo `devicePixelRatio`
  thực từ Gecko (`504 CSS px / 1080 px` → ~2.142857) thay vì hardcode;
  `selection_action()` Copy/Cut/Paste/SelectAll dùng
  `ClipboardService<OsClipboard>` (tương thích `nova-clipboard.c`); toolbar
  và handles vẽ bằng `nova-ui` trên các cửa sổ X11 shaped; script Gecko được
  bọc `return (...);` khi gọi `eval_content` (đồng thời sửa
  `tools/selection-rs/src/gecko.rs`: `js_replace_selection` trước đây thiếu
  `JS_COMMON` nên `editableKind`/`editableHost` undefined → Paste không chạy).
- `dbg.cmd` mới: `selftest`, `seldown x y`, `selmove x y`, `selup`,
  `selword x y`, `selaction copy|cut|paste|all`, `selclear`, `selinfo`.

> **Trạng thái máy thật (2026-12-22, ảnh boot `fb41f316…`):** đã build +
> triển khai `libfirefox_ui.a`, `ffx.c`, `nova_touch.c` và link
> `firefox-ui` trên điện thoại; `selftest` trả
> `sel=chào haptic=true hl=1 tb=62,398,316x96 copied=true cut=true paste=true
> ... => PASS`. Kiểm tra Gecko/page thật: `selword` tại "chào" cho
> `has=true text_len=4 rects=1`, toolbar `316×96`; click nút Sao chép ghi
> đúng `chào` vào `clipboard.d`; `selword` trong `<textarea>` cho
> `editable=Some(Textarea)`, toolbar `596×96`; sau khi copy "Xin", click nút
> Dán cho `sel paste chars=3 inserted=Some(3)` và giá trị textarea đổi
> `Xin chào thế giới` → `Xin Xin thế giới`.

Việc còn lại để hoàn thiện L1/L2:

1. Kéo **tay nắm** sau khi đã nhấc ngón (hiện handles là hình vẽ; kéo mở
   rộng trong lúc giữ ngón đã chạy qua `js_select_extend`).
2. Khi focus `<textarea>/<input>` làm OS keyboard hiện, chiều cao content
   Gecko đổi (1812→1248 px); cần tính lại rect/toolbar sau khi keyboard ổn
   định (hiện toolbar đặt theo layout trước khi bàn phím hiện).
3. Context menu link/ảnh native trong `firefox-ui` (hiện long-press link chọn
   từ luôn qua `js_select_word`).
4. `selftest` vẫn dùng `MemoryClipboard`; kiểm chứng hai chiều với
   `nova-clipboard.c`/Files đã thực hiện qua `OsClipboard` ở bước copy/paste
   trên máy thật.

### 7.2 Giai đoạn benchmark C (`tools/browser`, đã xoá 2026-12-23)

> Mã app C đã bị xoá khỏi repo; phần dưới giữ để tham khảo lịch sử.

`tools/browser/main.c` đã có `ctx_build()` (sheet ngữ cảnh "Sao chép"/"Tìm
bằng Google" theo `ctx_text`, link, ảnh) và `word_at(x, y, buf, cap)`,
`image_at`, `link_at`, `clipboard_set/get` (`nova-clipboard.h`). Cách nối
đề xuất:

- Thay `word_at` bằng logic `word_bounds` (Unicode, giữ dấu kết hợp) và bổ
  sung state anchor/focus + kéo tay nắm theo `DocumentSelectionState`.
- Hoặc gọi crate qua C ABI `extern "C"` mỏng (crate chỉ dùng `std`, không
  cần runtime đặc biệt) để dùng chung một nguồn logic với `firefox-ui`.
- Giữ nguyên định dạng clipboard: `OsClipboard` trong crate đã tương thích
  `nova-clipboard.c` nên copy ở trình duyệt này dán được ở app khác.

## 8. Kịch bản kiểm thử

Chạy host: `cd tools/selection-rs && cargo test` → **48 pass** (6 unit +
42 tích hợp).

| Kịch bản yêu cầu | Test tiêu biểu |
|---|---|
| Chọn văn bản trang thường | `word_bounds_vietnamese_and_combining_marks`, `hit_test_plain_text_returns_position_and_word`, `long_press_selects_word_with_haptic_and_toolbar`, `touch_slop_cancels_long_press_timer`, `long_press_without_tick_fires_on_release_and_swallows_click`, `long_press_on_whitespace_selects_nothing_and_swallows_click` |
| Chọn trong iframe (+ lồng nhau, cuộn/scale) | `hit_test_inside_iframe_with_scroll_and_transform`, `long_press_in_iframe_highlights_with_transform`, `iframe_scroll_change_recomputes_hit_testing`, `nested_iframe_hit_test_and_selection`, `iframe_selection_clipped_to_frame_viewport` |
| Nhấn giữ link/ảnh | `hit_test_link_image_and_link_wrapping_image`, `long_press_link_opens_context_menu_and_can_switch_to_text_selection`, `long_press_image_and_link_image_context_menus`, `user_select_none_is_distinguished_and_not_selectable`, `hit_test_distinguishes_editable_targets` |
| Kéo 2 tay nắm vượt qua nhau | `drag_handles_extend_and_cross_safely`, `drag_start_handle_past_end_flips_to_end_and_continues`, `drag_end_handle_left_past_start_flips_to_start`, `long_press_then_drag_finger_extends_selection`, `handle_hit_test_uses_touch_padding_and_prefers_nearest` |
| Zoom 150 % + xoay ngang | `zoom_150_landscape_rotation_hit_test_and_highlight`, `rotations_roundtrip_hit_testing`, `auto_scroll_delta_scales_with_page_zoom` |
| Copy/Paste tiếng Việt vào `<textarea>` | `paste_vietnamese_multiline_into_textarea`, `paste_into_single_line_input_collapses_line_breaks`, `paste_outside_editable_is_refused`, `cut_removes_editable_selection_and_copy_writes_clipboard`, `cut_on_non_editable_selection_does_nothing`, `select_all_and_cut_everything_in_textarea`, `select_all_document_skips_user_select_none_and_covers_multiple_nodes` |
| Auto-scroll mép + ẩn/hiện toolbar + IME | `edge_drag_auto_scrolls_with_ramp_and_hides_toolbar`, `manual_scroll_hides_toolbar_until_idle`, `toolbar_avoids_keyboard_inset_and_clamps_to_edges`, `toolbar_action_hit_testing_and_actions_matrix`, `editable_selection_shows_cut_and_paste_actions` |
| Bảo mật clipboard + làm sạch | `script_cannot_touch_clipboard_without_user_grant`, `sanitize_paste_rules_preserve_vietnamese`, `user_copy_truncates_on_utf8_boundary_and_rejects_empty`, `memory_clipboard_provider_roundtrip` |
| Adapter Gecko (giao thức JS) | `gecko::tests::parse_hit_*`, `parse_selection_info_rects_and_escaped_text`, `parse_replace_result_and_js_string_literal_escaping`, `scripts_embed_coordinates_and_never_touch_the_clipboard`, `coordinate_conversion_applies_scroll_zoom_rotation` |

Các test dùng byte offset UTF-8 thật của tiếng Việt (ví dụ `"Xin chào thế
giới"` dài 17 ký tự / **22 byte**; `"chào"` = byte 4..9; `"thế"` = 10..15).

## 9. Giới hạn & hướng tiếp theo

- Đã có overlay native cho toolbar + handles + native Gecko selection
  highlight (Gecko tự vẽ vùng chọn); chưa có kéo handle sau khi nhấc tay.
- `nova-touch` đã phát long-press/kéo mở rộng cho vùng content; handle
  (window 9/10) hiện chỉ để hiển thị, chưa nhận drag.
- Gecko: chưa hỗ trợ iframe khác origin và vị trí từng từ trong `<input>` nhiều
  dòng/cuộn ngang chính xác như contenteditable; paste vào contenteditable
  dùng `execCommand('insertText')` có fallback Range.
- `Document` trong crate là mô hình tối giản (không CSS layout thật): dùng
  cho benchmark C, harness headless và test logic; với Gecko, layout/hit-test
  do chính Gecko đảm nhiệm qua JS.
