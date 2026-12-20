# Font, cỡ chữ và kiểu chữ theo cài đặt hệ thống

Tài liệu nguồn sự thật cho quy tắc font UI và cách mọi ứng dụng trên
NovaLinux/LinuxViolet phải theo cài đặt font của hệ điều hành. Quy tắc bắt
buộc cho AI Agent nằm ở
[`.agents/prompts/font-no-pixel-prompt.md`](../.agents/prompts/font-no-pixel-prompt.md);
phần triển khai chi tiết của shell/nova-ui nằm ở [ui.md](ui.md) §15.33 và
[clipboard.md](clipboard.md) §Cỡ chữ hệ thống.

## 1. Quy tắc thiết kế (bắt buộc)

- **Mặc định dùng font outline/TrueType** cho mọi giao diện ứng dụng.
  **Không dùng font pixel/bitmap/dot-matrix/8×8/8×16 khi thiết kế**, kể cả
  face bitmap 8×16 của `nova-ui` hay `font8x8` của runtime QEAF — **trừ khi
  nhà phát triển yêu cầu rõ ràng** (khi đó ghi rõ phạm vi ngoại lệ vào
  README/changelog của thay đổi).
- **Cài đặt của OS là nguồn sự thật** cho phông chữ, cỡ chữ, độ đậm và chữ
  nghiêng của UI. App không được hard-code một phông/cỡ cố định thay cho cài
  đặt OS, không tự đặt zoom chữ riêng để bù hay thay thế `font_scale`.
- **Chữ phải là text sống**, không bake vào ảnh/bitmap; giữ đầy đủ dấu tiếng
  Việt và đo kích thước bằng API của toolkit (`nv_textw()`, `vqe_font_width()`,
  `qeaf_fonts_measure()`/`measure()`), không tự tính ô 8 px.
- **Preview/thiết kế phải render đúng family outline** sẽ dùng trên máy, không
  chốt thiết kế bằng preview font pixel.
- Nội dung web (Chromium/Gecko/browser) theo CSS/web của trang; chrome native
  của app vẫn theo các quy tắc dưới đây. App được phép có lựa chọn font/cỡ
  riêng cho **nội dung** (ví dụ tài liệu, code editor), nhưng UI chrome phải
  theo cài đặt OS và không được giả vờ lựa chọn nội dung là cài đặt hệ thống.

## 2. Cài đặt trên máy

### Vị trí trong Cài đặt

- **Cài đặt → Hiển thị → Tùy chỉnh hiển thị**
  (`A_DISPLAY_CUSTOM` → `vq_build_display_custom()` trong
  `tools/shell-vq/screens_system.c`):
  - **Phông chữ** (bấm để luân phiên): Roboto → Montserrat → Ubuntu →
    DejaVu Mono.
  - **Cỡ chữ**: 5 mức Nhỏ 85% / Mặc định 100% / Lớn 115% / Rất lớn 130% /
    Cực lớn 150% (dùng chung với Trợ năng).
  - **Độ đậm**: Chuẩn (0) / Đậm vừa (1) / Đậm (2).
  - **Chữ nghiêng**: bật/tắt.
  - **Thu phóng màn hình** (riêng): Mặc định 100% / Chữ lớn 110% / Lớn 120%.
  - **Đặt lại mặc định**: xoá `font_family`, `font_weight`, `font_italic`, trả
    `font_scale` về 100%; **không** đặt lại `display_scale`.
- **Cài đặt → Trợ năng → Kích thước chữ** (`A_ACC_FONT` →
  `vq_font_cycle()`): luân phiên cùng 5 mức 85–150% ở trên.

### File trạng thái

| File trong `/opt/state/` | Giá trị | Mặc định | Ý nghĩa |
|---|---|---|---|
| `font_family` | `0..3` | `0` (Roboto) | 0 Roboto, 1 Montserrat, 2 Ubuntu, 3 DejaVu Mono; ngoài khoảng → 0 |
| `font_scale` | phần trăm, kẹp `70..200` | `100` | Cỡ chữ toàn hệ thống; UI chỉ đưa ra 5 preset `85/100/115/130/150` |
| `font_weight` | `0..2` | `0` | 0 Chuẩn, 1 Đậm vừa, 2 Đậm; ngoài khoảng bị kẹp |
| `font_italic` | `0/1` | `0` | 1 = bật chữ nghiêng |
| `display_scale` | phần trăm, kẹp `85..130` | `100` | Zoom bố cục **chỉ của shell** (100/110/120); không phải cỡ chữ app |

- Font đóng gói trong `/usr/share/fonts/`: `Roboto.ttf` (mặc định),
  `Montserrat-Medium.ttf`, `Ubuntu.ttf`, `DejaVuSansMono.ttf`; icon dùng
  `MaterialIcons.ttf`. Không có tải font do người dùng chọn.
- **Giới hạn glyph:** `nova-ui` không tự fallback từng glyph; gặp glyph thiếu
  sẽ vẽ `?`. Roboto/Montserrat có glyph tiếng Việt; Ubuntu thiếu nhiều dấu
  tiếng Việt — khi người dùng chọn Ubuntu, chữ có dấu có thể thành `?` là
  giới hạn đã biết của font đó, không phải lỗi app.

## 3. Cách từng tầng áp dụng

### Shell VQE (`tools/shell-vq`, `tools/shell/shell_core.c`)

- `shell_font(px)` nhân `font_scale` (`px * scale / 100`, tối thiểu 6 px), rồi
  mở TTF đã chọn qua `vqe_font_open_style(path, eff, weight, italic)`. Cache
  font khoá theo `(eff, family, weight, italic)` nên đổi cài đặt áp dụng ngay
  khi vẽ lại màn hình.
- `SDP()` nhân thêm `display_scale` cho **toàn bộ bố cục shell** (kích thước
  điều khiển + chữ), độc lập với `font_scale` nên có thể cộng dồn.
- Độ đậm là mực cộng thêm ngang mỗi glyph; nghiêng là shear ~22% chiều cao;
  advance được nới tương ứng để chữ không chồng và `vqe_font_width()` khớp với
  phần vẽ.

### App native dùng `nova-ui` (`tools/ui-kit/nova-ui.{c,h}`)

- Gọi `nv_text()`/`nv_textw()`/`nv_text_center()`/`nv_text_right()` với
  tham số `s` **chưa nhân** như bình thường; toolkit tự nhân `font_scale` theo
  `nv_font_scale_percent()` (kẹp 70..200), tự dùng family
  `nv_font_family_index()`, weight `nv_font_weight()` và italic
  `nv_font_italic()`. App **không** tự nhân hệ số thứ hai và không tự đọc các
  file `/opt/state/font_*` — dùng API `nv_font_*()` nếu cần biết giá trị.
- `nv_font_scale_set(pct)`, `nv_font_family_set(i)`, `nv_font_weight_set(w)`,
  `nv_font_italic_set(on)` và `nv_font_reset()` chỉ dành cho màn hình cài đặt
  của OS; app thường không gọi.
- Giá trị được cache trong tiến trình: **app đang mở chỉ nhận thay đổi sau
  khi mở lại** (shell áp dụng ngay vì tự rebuild). Đây là hành vi đã biết,
  đừng thiết kế app dựa vào việc đọc lại giữa chừng.
- Đường TTF áp dụng family/weight/italic; **fallback bitmap 8×16 chỉ nhân cỡ**
  và giữ nguyên kiểu/độ đậm/nghiêng khi thiếu TTF. Icon Material qua
  `nv_icon()` không đổi theo family/weight/italic.
- App native tự vẽ TTF bằng VQGraphies thay vì `nv_text` phải tự đọc
  `nv_font_family_path(nv_font_family_index())`, `nv_font_weight()`,
  `nv_font_italic()`, `nv_font_scale_percent()` và truyền vào
  `vqe_font_open_style()`/tính cỡ hiệu dụng; không hard-code đường dẫn TTF.

### App QEAF (`.qeapp` chạy trên `qeaf-run`)

- Runtime ABI v8 ánh xạ **chỉ cỡ chữ** xuống app qua
  `font_scale_percent()` / `qeaf_font_scale_percent(api)`:
  - đọc `/opt/state/font_scale`, mặc định 100, **kẹp 85–150** (giá trị lưu
    ngoài khoảng 85–150 bị runtime kẹp về biên);
  - ABI v6/v7 hoặc runtime không có bảng v8 trả về `100`;
  - đọc **một lần lúc khởi động**; đổi trong Cài đặt có hiệu lực ở lần chạy
    app sau. Không poll giữa chừng, không hard-code hệ số zoom khác.
- App nhân mọi cỡ chữ Material của mình theo giá trị đó trước khi vẽ. Với
  `org.vqeafengine.fonts` dùng
  `qeaf_fonts_scaled_size(logical, percent)` (C) / `fonts::scaled_size` (Rust);
  app tự vẽ theo lưới 8 px thì nhân theo bội số 8 px như `OS_SERVICES.md`.
- **Chưa có API QEAF cho `font_family`, `font_weight`, `font_italic`** trong
  ABI v8/v9. `.qeapp` không được giả vờ rằng phông/độ đậm/nghiêng của OS đã
  áp dụng, không đọc trực tiếp `/opt/state/font_*`, và vẫn phải dùng font
  outline nhúng (`org.vqeafengine.fonts`/VQGraphies) theo family thiết kế của
  app; chỉ cỡ chữ là tự động theo OS. Nếu tương lai bổ sung API, rule sẽ cập
  nhật tại đây.
- Manifest `font`/`fonts/font_catalog.json` chỉ là metadata thiết kế/validation;
  LinuxViolet và `qeaf-sim` không đọc để đổi font runtime.

### Preview host

- `NOVA_FONT_DIR` (thư mục chứa 4 TTF) và `NOVA_FONT_FILE` (override TTF mặc
  định) chọn đường dẫn font khi preview.
- Host shim `shell` hỗ trợ `NOVA_FONT_FAMILY`, `NOVA_FONT_WEIGHT`,
  `NOVA_FONT_ITALIC` (chỉ trong preview) hoặc ghi trực tiếp các file
  `/opt/state/font_*`. Preview phải phản ánh đúng family/weight/italic/scale
  sẽ dùng trên máy.

## 4. Quy tắc cho AI Agent khi làm UI

1. Xác định app thuộc tầng nào (shell VQE, nova-ui, QEAF) và dùng đúng API
   tương ứng ở §3; không tự đọc/ghi file `/opt/state/font_*` trong app thường.
2. Chừa chỗ cho **85–150%** (và 70–200% nếu dùng `nv_font_scale_percent`):
   đo bề rộng bằng `nv_textw()`/`vqe_font_width()`/`measure()`, cắt hoặc wrap
   theo bề rộng đo được, không giả định chiều cao dòng cố định.
3. Không tự nhân `display_scale` trong app; đó là zoom bố cục shell. Không
   nhân đôi `font_scale` (toolkit đã nhân).
4. Chọn family có glyph tiếng Việt đầy đủ cho nội dung người dùng đọc (mặc
   định an toàn là Roboto); không vẽ glyph pixel thay thế khi thiếu dấu.
5. Khi báo PASS phải kiểm:
   - preview/ảnh chụp ở 85%, 100%, 150% không tràn/cắt chữ quan trọng;
   - đổi family (Roboto ↔ Montserrat/Ubuntu/DejaVu Mono), weight và italic
     trên shell/native app hiển thị đúng sau khi mở lại app;
   - QEAF: `qeaf_font_scale_percent()` trả 85–150 và mọi cỡ chữ nhân theo;
     không tuyên bố QEAF theo family/weight/italic của OS;
   - không còn đường vẽ font pixel/bitmap/8×8 trong UI chính (trừ ngoại lệ
     có yêu cầu tường minh của developer, đã ghi README/changelog).

## 5. Liên hệ

- Quy tắc font bắt buộc cho AI Agent (LinuxViolet):
  [`.agents/prompts/font-no-pixel-prompt.md`](../.agents/prompts/font-no-pixel-prompt.md).
- Skill UI: [`.opencode/skills/novalinux-ui/SKILL.md`](../.opencode/skills/novalinux-ui/SKILL.md).
- VQEAFEngine: `ai/prompts/font-no-pixel-prompt.md`,
  `docs/OS_SERVICES_PROMPT.md`, `docs/OS_SERVICES.md`, `docs/FONTS.md`,
  `docs/FONTS_LIBRARY.md`.
