# Prompt — Quy tắc font mới: không dùng font pixel cho ứng dụng & theo cài đặt hệ điều hành

> Prompt/rule bắt buộc cho AI Agent khi thiết kế hoặc sửa UI ứng dụng QEAPP,
> ứng dụng OS NovaLinux và preview/designer. Người dùng (nhà phát triển) có
> quyền yêu cầu ngoại lệ tường minh; nếu không có yêu cầu đó, **mặc định dùng
> font outline/TrueType, không dùng font pixel/bitmap**, và **phông chữ / cỡ
> chữ / độ đậm / chữ nghiêng của UI phải theo cài đặt hệ điều hành LinuxViolet**.

## 1. Luật mặc định

1. **Không dùng font pixel/bitmap/dot-matrix làm font giao diện ứng dụng.**
   Cấm mặc định: `font8x8`, `font8x16`, glyph tự vẽ bằng ô điểm, bitmap font
   nhúng, ảnh chữ đã raster, `bitcount-single`/`pixel`-style và mọi tổ hợp
   glyph thô 8×8/8×16. Đây chỉ là fallback kỹ thuật của runtime, không phải
   lựa chọn thiết kế.
2. **Dùng font outline/TrueType mới** (Google Fonts/OFL hoặc font catalog):
   Roboto, Inter, Be Vietnam Pro, Ubuntu, Google Sans Flex, Montserrat,
   Open Sans, Noto Sans, Kanit, Prompt, Playfair Display, Oswald... Chọn family
   có glyph tiếng Việt đầy đủ; khi thiếu dấu dùng fallback Roboto.
3. **Áp dụng cho mọi tầng UI:**
   - **QEAPP C/Rust:** dùng thư viện `org.vqeafengine.fonts`
     (`framework/application_api/qeaf_fonts.h`, `docs/FONTS_LIBRARY.md`) hoặc
     render outline font (TTF/OTF) thật qua VQGraphies/`blit_pixels`; khai báo
     family trong `fonts/font_catalog.json`/`manifest.font` chỉ là metadata
     thiết kế — phải đảm bảo app thực sự vẽ bằng font outline đó, không quay
     về face 8×8 của runtime.
   - **NovaLinux native (C/Rust UI kit):** dùng TTF qua `nv_text`/`nv_textw`
     (mặc định Roboto; family chọn qua `/opt/state/font_family`: Roboto,
     Montserrat, Ubuntu, DejaVu Mono) và `nv_icon`/MaterialIcons cho icon;
     không tự vẽ glyph pixel hay dùng `font8x16.h` làm giao diện chính.
   - **Preview/designer/mock:** render đúng family outline sẽ dùng trên máy;
     không dùng preview pixel để “chốt” thiết kế.
4. **Không bake chữ vào bitmap/ảnh.** Chữ phải là text sống để đổi ngôn ngữ,
   scale hệ thống (`qeaf_font_scale_percent()` / `/opt/state/font_scale`
   85–150%), accessibility và layout không bị cắt.
5. **Không dùng hash framebuffer để chứng minh đổi font trên `qeaf-sim`** —
   simulator/runtime cũ có thể bỏ qua `manifest.font` và vẽ face 8×8. Bằng
   chứng đúng là app gọi font library/outline renderer và ảnh chụp hiển thị
   glyph outline, có dấu tiếng Việt, không tofu.
6. **`manifest.font` không phải font runtime trên LinuxViolet.** Nếu chỉ đổi
   `manifest.font` mà app chưa render TTF thì coi như chưa đạt luật font.
7. **Kiểm tra tối thiểu trước khi báo PASS:**
   - Không còn `font8x8`/`font8x16`/glyph bitmap trong đường vẽ UI chính.
   - Có ít nhất một màn hình/chuỗi tiếng Việt có dấu và không bị `?`/tofu.
   - Kiểm tra ở mức chữ 85%, 100%, 150% không tràn/cắt.
   - Ảnh preview/screenshot cho thấy nét chữ outline, không phải lưới pixel.

## 2. Theo cài đặt hệ điều hành LinuxViolet (bắt buộc)

Nguồn sự thật đầy đủ:
`D:\os-system\LinuxViolet\docs\fonts.md` (cùng `docs/ui.md` §15.33,
`docs/clipboard.md` §Cỡ chữ hệ thống). Cài đặt UI nằm ở **Cài đặt → Hiển thị →
Tùy chỉnh hiển thị** và **Cài đặt → Trợ năng → Kích thước chữ**, lưu trong
`/opt/state/`:

| File | Giá trị | Mặc định | Ý nghĩa |
|---|---|---|---|
| `font_family` | `0..3` | `0` (Roboto) | 0 Roboto, 1 Montserrat, 2 Ubuntu, 3 DejaVu Mono; ngoài khoảng → 0 |
| `font_scale` | `70..200` (5 preset `85/100/115/130/150`) | `100` | Cỡ chữ toàn hệ thống |
| `font_weight` | `0..2` | `0` (Chuẩn) | 0 Chuẩn, 1 Đậm vừa, 2 Đậm (synthetic ink) |
| `font_italic` | `0/1` | `0` | Chữ nghiêng (synthetic shear ~22%) |
| `display_scale` | `85..130` (preset `100/110/120`) | `100` | Zoom bố cục **chỉ của shell**, không phải cỡ chữ app |

Family: 0 Roboto (`Roboto.ttf`), 1 Montserrat, 2 Ubuntu, 3 DejaVu Mono;
không auto fallback từng glyph trong `nova-ui` — Roboto/Montserrat có glyph
tiếng Việt, Ubuntu thiếu nhiều dấu (có thể ra `?`). “Đặt lại mặc định” xoá
`font_family`/`font_weight`/`font_italic` và trả `font_scale` về 100%, không
đổi `display_scale`.

**App native dùng `nova-ui` / shell VQE:**
- Dùng `nv_text`/`nv_textw` (hoặc `shell_font(px)` trong shell-vq) với cỡ `s`
  gốc; toolkit **tự nhân** `font_scale` và tự áp family/weight/italic. Không
  tự nhân thêm hệ số thứ hai, không hard-code zoom, không tự đọc/ghi
  `/opt/state/font_*` trong app thường (dùng `nv_font_*()` nếu thực sự cần).
- Giữ `s` gốc cho hình học; luôn đo bề rộng bằng `nv_textw()`/
  `vqe_font_width()`/`measure()`; layout phải chịu được 85–150% (và 70–200%
  nếu đọc state) không tràn/cắt chữ quan trọng.
- **Không** nhân `display_scale` trong app — đó là zoom bố cục của shell
  (`SDP()`); `font_scale` mới là cỡ chữ.
- App dùng VQGraphies tự mở TTF phải đọc `nv_font_family_path(
  nv_font_family_index())`, `nv_font_weight()`, `nv_font_italic()`,
  `nv_font_scale_percent()` và truyền vào `vqe_font_open_style()`; không
  hard-code đường dẫn `.ttf`.
- Giá trị được cache theo tiến trình: app đang mở chỉ nhận thay đổi sau khi
  mở lại (shell áp dụng ngay). Icon Material qua `nv_icon` không đổi family/
  weight/italic; fallback bitmap 8×16 chỉ nhân cỡ và giữ nguyên kiểu — fallback
  chỉ là đường kỹ thuật khi thiếu TTF.

**App QEAF (`.qeapp` trên `qeaf-run`):**
- Runtime ABI v8 chỉ ánh xạ **cỡ chữ** qua `qeaf_font_scale_percent(api)`:
  đọc `/opt/state/font_scale`, mặc định 100, **kẹp 85–150**; trên ABI v6/v7
  hoặc runtime không có bảng v8 trả `100`. Đọc **một lần lúc khởi động**; đổi
  trong Cài đặt có hiệu lực lần chạy app sau; không hard-code hệ số zoom khác.
- Nhân mọi cỡ chữ Material theo giá trị đó trước khi vẽ; với
  `org.vqeafengine.fonts` dùng `qeaf_fonts_scaled_size(logical, percent)` /
  `fonts::scaled_size`; app tự vẽ theo lưới 8 px thì nhân theo bội số 8 px.
- **ABI v8/v9 chưa có API cho `font_family`, `font_weight`, `font_italic`.**
  Không được giả vờ rằng family/weight/italic của OS đã áp dụng, không đọc
  trực tiếp `/opt/state/font_*`; app vẫn dùng font outline nhúng theo family
  thiết kế của mình. Chỉ cỡ chữ là theo OS.
- `manifest.font`/`fonts/font_catalog.json` chỉ là metadata thiết kế và
  validation; không phải cơ chế đổi font runtime.

**Preview host:** dùng `NOVA_FONT_DIR`/`NOVA_FONT_FILE` cho đường dẫn font và
`NOVA_FONT_FAMILY`/`NOVA_FONT_WEIGHT`/`NOVA_FONT_ITALIC` (shell host shim)
hoặc file `/opt/state/font_*` để dựng preview đúng family/weight/italic/scale
sẽ thấy trên máy.

**Kiểm chứng bắt buộc cho phần OS settings:**
- Native/shell: đổi family (Roboto ↔ Montserrat/Ubuntu/DejaVu Mono), weight,
  italic thấy đúng sau khi mở lại app; 85/100/150% không cắt chữ; không cộng
  nhầm `display_scale` vào app.
- QEAF: đặt `/opt/state/font_scale` (ví dụ 85/150) và xác nhận
  `qeaf_font_scale_percent()` trả 85/150 và cỡ chữ nhân đúng; trên v6/v7 trả
  100. Không tuyên bố QEAF theo family/weight/italic của OS.

## 3. Ngoại lệ duy nhất

Chỉ dùng font pixel/bitmap khi **nhà phát triển yêu cầu rõ ràng**, ví dụ:

> “Dùng font pixel/bitmap cho app này” hoặc “Dùng `bitcount-single`/8×8 cho
> tiêu đề, còn lại dùng font thường”.

Khi đó:

- Ghi rõ phạm vi ngoại lệ (toàn app hay chỉ một thành phần trang trí), family
  và kích thước tối thiểu; không tự mở rộng sang màn hình khác.
- Vẫn giữ tiếng Việt có dấu/fallback nếu văn bản là nội dung người dùng đọc;
  không dùng pixel font cho body text nếu developer chỉ yêu cầu trang trí.
- Ghi chú ngoại lệ vào README/changelog của thay đổi để agent sau không nhầm
  là lỗi.

Không có yêu cầu tường minh đó thì **không được** chọn font pixel vì lý do
“cho giống game”, “cho nhẹ”, “cho nhanh” hay “runtime đang vẽ 8×8”.

## 4. Checklist trả lời của AI Agent

Trước khi code, agent tự kiểm tra:

- [ ] Tôi đang chọn font outline/TrueType nào? Có trong `fonts/font_catalog.json`
      hoặc `tools/ui-kit/fonts/` không?
- [ ] App thực sự gọi renderer outline (`qeaf_fonts.h` / VQGraphies / TTF
      native) chứ không chỉ đổi `manifest.font`?
- [ ] Có glyph tiếng Việt và fallback chưa?
- [ ] Có vô tình dùng `font8x8`/`font8x16`/bitmap glyph hoặc bake chữ vào ảnh
      không?
- [ ] App có theo cài đặt OS chưa: native dùng `nv_text`/`nv_textw` (tự scale
      + family/weight/italic) không tự nhân đôi; QEAF đọc
      `qeaf_font_scale_percent()` một lần và nhân mọi cỡ chữ không?
- [ ] Layout đã thử 85/100/150% và không cộng nhầm `display_scale` chưa?
- [ ] Có tuyên bố sai rằng QEAF nhận `font_family`/`font_weight`/`font_italic`
      từ OS không?
- [ ] Có yêu cầu tường minh của nhà phát triển cho font pixel không? Nếu có,
      phạm vi ngoại lệ đã ghi chưa?

Nếu câu trả lời cho “font outline” là chưa rõ, dừng và hỏi lại thay vì mặc
định quay về font pixel.
