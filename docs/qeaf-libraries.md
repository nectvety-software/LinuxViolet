# Thư viện SDK QEAF header-only trên NovaLinux

LinuxViolet mirror **toàn bộ header thư viện công khai** của VQEAFEngine
(`VQEAF SDK 0.1.0`) vào `tools/qeaf/include/` để `make-qen.py`, các app mẫu và
kiểm thử host biên dịch được cùng bộ API với SDK. Các thư viện này là
**header-only C11 freestanding**: trình biên dịch nhúng thẳng vào `.qen` của
app, **không thêm bảng hàm ABI, không thêm entry runtime và không thêm dịch vụ
OS**.

- **ABI runtime OS:** nay là **v2–v11** (v6/v7/v8/v9/v10/v11), xem
  `docs/qeaf.md`; v11 thêm OS audio service (`qeaf_audio.h`, `nova-audiod`,
  quyền `audio.playback`/`audio.capture`) nhưng các thư viện header-only bên
  dưới vẫn giữ giới hạn model/hook của chúng (ABI v11 chỉ có PCM sink/source,
  chưa có decoder trong ABI). `qeaf-run`, `qen_loader`, `qeaf-verify` và
  `qeaf-install` đọc cùng bộ header này.
- **Nguồn sự thật:** `D:\desktop-webapps\VQEAFEngine`
  - `framework/application_api/*.h` — 41 header ABI/thư viện
  - `framework/render/*.h` — 3 header render backend
  - `libs/qeafjson/include/qeaf_json.h` — 1 header JSON
  - Tổng: **45 header** trong mirror (SDK hiện có thêm `qeaf_sfx.h` chưa sync;
    `check-headers.sh` báo drift upstream này), mirror byte-for-byte, không vá
    nội dung.
- **Đóng gói SDK:** VQEAFEngine phát hành các thư viện trên thành package
  `.vqe` (`org.vqeafengine.*`, kind `header`) trong `dist/vqe/`; bundle
  `vqeafengine-libraries-0.1.0.vqe` gom các gói này cùng VQGraphies và OS UI
  packages. OS chỉ mirror header để build/chạy app; SDK vẫn là nơi quản lý
  nguồn, tài liệu chi tiết và package `.vqe`.

## 1. Kiểm tra mirror

```sh
cd tools/qeaf
bash check-headers.sh
# header mirror: 44 files match .../VQEAFEngine SDK header dirs
# header compile (x86_64): 44 headers OK
# header compile (arm64): 44 headers OK
# HEADERS_OK (44 headers, x86_64 + arm64)
```

`check-headers.sh` so từng file bằng `cmp` với 3 thư mục nguồn của VQEAFEngine
(đặt `VQEAFENGINE=...` nếu checkout ở chỗ khác), rồi compile syntax-only từng
header riêng với cờ freestanding giống SDK (`-std=c11 -ffreestanding -fPIC
-fno-stack-protector -fno-jump-tables -Wall -Wextra`, thêm `-mstrict-align`
cho arm64). Header được giữ nguyên văn nên cảnh báo của GCC trên một vài cấu
trúc upstream không làm fail; `make-qen.py` đưa `tools/qeaf/include` vào bằng
`-isystem` để cảnh báo từ header SDK không bị `-Werror` biến thành lỗi build
app.

## 2. Danh mục header đã sync

| Package SDK (`org.vqeafengine.*`) | Header trong `tools/qeaf/include/` | Vai trò |
|---|---|---|
| `qeaf` | `qeaf_api.h`, `qeaf_native_abi.h`, `qeaf_audio.h`, `qeaf_drives_api.h` | Bảng ABI v1–v11, kiểu module/input/permission, wrapper audio service, host drives API |
| `responsive` | `qeaf_responsive.h` | Layout theo kích thước, xoay, insets, input và nhịp khung hình |
| `material` | `qeaf_material.h` | Helper Material trên bảng v6 |
| `button-effects` | `qeaf_button_effects.h` | State layer, ripple/splash, hiệu ứng nút Material 3 |
| `box-shadow` | `qeaf_box_shadow.h` | 96 preset box-shadow RGB565 |
| `popup-notify` | `qeaf_popup_notify.h` | Hàng đợi thông báo pop-up, word-wrap, countdown |
| `http` | `qeaf_http.h`, `qeaf_http2.h` | State machine HTTP/1.1, HTTP/2 h2c + HPACK trên transport vtable |
| `dynamic-components` | `qeaf_dynamic_components.h` | Registry component động, thuộc tính, schema/layout |
| `radio` | `qeaf_radio.h` | Preset radio + nhãn |
| `floating-view` | `qeaf_floating_view.h` | Cửa sổ nổi: show/dismiss, drag, overlap 9 gravity |
| `plyr` | `qeaf_plyr.h` | Model media player (không decoder/audio sink) |
| `flubber` | `qeaf_flubber.h` | Preset animation |
| `game2d` | `qeaf_game.h` | Tile map, sprite, camera, input, RNG cho game 2D |
| `game3d` | `qeaf_game3d.h` | Rasterizer phần mềm 2.5D/3D, depth, mesh, billboard |
| `render` | `qeaf_render.h`, `backend_soft.h`, `backend_gpu.h` | Interface backend render; soft wraps rasterizer; GPU là stub |
| `gamepad-ui` | `qeaf_gamepad_ui.h` | Joystick + nút A/B/X/Y |
| `media` | `qeaf_videoplayer.h`, `qeaf_musicplayer.h` | Wrapper model media player/video |
| `net` | `qeaf_net.h` | Wrapper socket ABI v9 (`net.internet`) |
| `os-services` | `qeaf_os_services.h`, `qeaf_storage.h`, `qeaf_time.h` | Clipboard/IME/font scale v8, storage và đồng hồ v7 |
| `permissions` | `qeaf_permissions.h` | Catalog + policy quyền |
| `audiofy` | `qeaf_audiofy.h` | Model playlist/transport/track/focus kiểu Audiofy |
| `cellular` | `qeaf_cellular.h` | Model PLMN/SIM/register/data/IMS/call/SMS |
| `visual-feedback` | `qeaf_visual_feedback.h` | Scale/bounce, ripple, highlight, morph, elevation, glow, shimmer, tilt, jelly, spinner/progress |
| `haptic` | `qeaf_haptic.h` | Pattern rung + mẫu âm thanh chạm + gating/cooldown |
| `json` | `qeaf_json.h` | Parser/writer JSON không malloc (caller cấp node pool) |
| `volume` | `qeaf_volume.h` | Model volume HUD 3 luồng + host hooks + renderer vtable |
| `fonts` | `qeaf_fonts.h` | Dữ liệu font Google Fonts nhúng để app tự render TTF |

Các header ABI/runtime trước đây (`qeaf_api.h`, `qeaf_native_abi.h`,
`qeaf_time.h`, `qeaf_storage.h`, `qeaf_net.h`, `qeaf_os_services.h`,
`qeaf_material.h`, `qeaf_game.h`, `qeaf_game3d.h`) vẫn giữ nguyên
byte-for-byte; đợt sync này bổ sung 25 header còn thiếu (gồm toàn bộ thư viện
mới và các thư viện SDK đã có trước đó nhưng OS chưa mirror).

- **Driver census API:** `qeaf_drives_api_v1` trong `qeaf_drives_api.h` được
  hiện thực trên LinuxViolet bởi `qeaf_drives_api()` trong `libnova_drives.a`
  (`tools/drives-rs/crates/drv-os`): `count()=27` feature, `info()` trạng thái
  `READY/DEGRADED/FAILED/DEFERRED`, `report()` text; xem `docs/drives.md`.

## 3. Thư viện mới — giới hạn thật trên ABI v9..v11

Các thư viện dưới đây là **model/policy + hook do app tự gắn**. Chúng không
tự mở phần cứng, không tự gọi service OS; ABI v11 bổ sung PCM sink/source qua
`qeaf_audio.h` ở tầng runtime riêng, còn các model này vẫn không tự phát âm
thanh hay thay đổi prefix ABI cũ.

### `qeaf_visual_feedback.h` (`org.vqeafengine.visual-feedback`)

- State do app sở hữu; mọi đường cong tính bằng số nguyên từ `now_ms`, cùng
  input cho cùng khung hình.
- Gồm 5 hiệu ứng gốc (scale/bounce, ripple/ink wave clip theo rounded rect,
  highlight, state morph, elevation) và nhóm mở rộng (glow, shimmer, rim,
  tilt, magnetic icon, jelly, icon micro-animation, spinner → check, progress
  ring).
- Vẽ qua `qeaf_app_api_v6` (`fill_rounded_rect`, `draw_elevation`, ...); app
  phải gọi lại `qeaf_vf_paint()` trong `on_tick` khi còn animation.
- Giới hạn: không đọc ngược framebuffer (ripple/highlight trộn với `base` app
  truyền vào), RGB565 không có alpha thật, không blur.
- Shell VQE dùng thư viện này qua `tools/shell-vq/feedback_vq.c` (trộn hiệu ứng
  lên canvas RGBA 32-bit): tap trên VQE node (card, tile, row, nút) và
  `vq_feedback_region()` cho control tự vẽ (PIN keypad, dialer điện thoại).

### `qeaf_haptic.h` (`org.vqeafengine.haptic`)

- Pattern rung (TICK/LIGHT/HEAVY/TOGGLE/DOUBLE/LONG_PRESS/SUCCESS/ERROR) và
  mẫu âm thanh chạm (CLICK/TOGGLE/POP/ERROR), envelope biên độ motor, cooldown
  30 ms mỗi kênh, `reduced` chia đôi biên độ và tắt tiếng.
- App gắn `qeaf_haptic_emit_fn` / `qeaf_audio_emit_fn`; không có emitter thì
  no-op, không crash. Mặc định touch sounds tắt (`sound_gain = 64`).
- **Không có vibrator trong ABI v9..v11, và không có audio sink ở v9/v10**:
  ABI v11 có PCM sink/source non-blocking qua `qeaf_audio.h` (`nova-audiod`)
  nhưng `qeaf_haptic.h` vẫn chỉ mô hình hoá pattern + emitter do app gắn.

### `qeaf_cellular.h` (`org.vqeafengine.cellular`)

- Model PLMN/MCC/MNC, ePDG FQDN (TS 23.003), SIM/eSIM + activation code, quét
  và đăng ký mạng, APN/data bearer, IMS/Wi-Fi Calling/VoLTE, handover, call,
  SMS, signal bars.
- Bảng từ vựng/không gian trạng thái khớp driver bare-metal
  `drv-telephony` (QMI/GLINK/QRTR) và `drv-audio` (WCD9375/MBHC) trong
  `REDMI-NOTE-7-PRO/drives`, nhưng **ABI v9..v11 không có service modem, SIM,
  telephony hay thoại**: v11 chỉ có PCM audio service (`nova-audiod`), còn
  cellular vẫn là model phía app.
- Không log `Ki`/`OPc`; khi thử lab chỉ dùng PLMN test `001/01` và khoá SIM tự
  tạo.

### `qeaf_audiofy.h` (`org.vqeafengine.audiofy`)

- Port phần model của Audiofy: playlist cố định 64 item, transport
  play/pause/stop/seek/next/prev/speed/repeat/shuffle, track
  audio/video/subtitle, focus/audio session, resize/touch-lock/equalizer,
  catalog định dạng + HLS/DASH/SmoothStreaming.
- `QEAF_AFY_HAS_AUDIO = 0`: không có decoder trong ABI; `qeaf_afy_advance()`
  chỉ tiến đồng hồ theo `dt_ms` × speed. ABI v11 đã có PCM sink/source
  (`qeaf_audio_open/write/close`) để app tự decode rồi phát, nhưng header
  audiofy vẫn là model/UI thuần, không tự nối vào audio service.

### `qeaf_permissions.h` (`org.vqeafengine.permissions`)

- Catalog/policy quyền: 9 quyền ABI v11 thực sự cấp (`ui.display`,
  `input.receive`, `storage.read`, `storage.write.app`, `media.read`,
  `net.internet`, `ui.overlay`, `audio.playback`, `audio.capture`) cộng danh
  mục mở rộng kiểu Android có `bit == 0` (camera, location, notification,
  ...).
- `qeaf_perm_available()` trả 0 cho quyền chưa có service; `qeaf_perm_granted`
  không bao giờ giả cấp. ABI v11 chưa có hộp thoại từng quyền, "chỉ lần này",
  auto-reset hay privacy indicator — runtime vẫn cấp theo manifest lúc cài.
- Đối chiếu OS: `qeaf_host_permissions()` và `qeaf-verify.c` dùng đúng 9 tên
  quyền trên; manifest chứa quyền ngoài danh sách bị `qeaf-verify` từ chối.

### `qeaf_volume.h` (`org.vqeafengine.volume`)

- Model HUD âm lượng OS (3 luồng media/call/alarm, state key
  `/opt/state/volume*`, phím 114/115 hold 400 ms repeat 80 ms, mute/DND, hình
  học HUD thu gọn/mở rộng, nhãn tiếng Việt).
- Mọi đọc/ghi file và gọi `/usr/bin/volume-set` đi qua `qeaf_vol_host_t`; vẽ
  qua renderer vtable. Không có hook thì state chỉ nằm trong RAM.

### `qeaf_fonts.h` (`org.vqeafengine.fonts`)

- Chứa dữ liệu font TTF nhúng (Inter/Roboto, ...), header ~7,8 MB; app dùng để
  tự raster text thật thay vì glyph 8×8 của runtime.
- `qeaf-run`/`qeaf_host.c` vẫn chỉ vẽ glyph ASCII 8×8 và không đọc
  `manifest.font`; muốn font thật app phải tự render từ `qeaf_fonts.h` hoặc
  file font riêng.

### `qeaf_date_picker.h`, `qeaf_time_picker.h`, `qeaf_menu.h` (VQEAFEngine `.vqe`)

- Ba thư viện header-only C11 freestanding lấy từ
  `D:\desktop-webapps\VQEAFEngine\dist\vqe`:
  `vqeafengine-date-picker-0.1.0.vqe`, `vqeafengine-time-picker-0.1.0.vqe`,
  `vqeafengine-menu-0.1.0.vqe`; header được mirror byte-for-byte vào
  `tools/qeaf/include/` (khớp `framework/application_api/` của SDK).
  Bản nâng cấp 2026-12-22 của date-picker (`580d71b9…`, 30.733 B) và
  time-picker (`95f938c8…`, 34.399 B) thêm `ime_active`,
  `qeaf_cal_edit_start/set_text/key` và `qeaf_tp_edit_start/set_text/key`
  (nhập ngày/giờ cục bộ không cần OS IME, bút chì vẽ lại); `qeaf_menu.h`
  (`a593bc0f…`) giữ nguyên API.
- Chỉ cần hai callback của `qeaf_app_api_v6`: `fill_rounded_rect` và
  `blit_pixels` (font outline Inter nhúng trong `qeaf_fonts.h` vẽ từng dải
  pixel qua `blit_pixels`).
- Shell VQE dùng qua `tools/shell-vq/datetime_vq.c` (`datetime_vq.h`):
  dialog vẽ vào canvas RGBA 672×960 (hệ toạ độ tham chiếu của thư viện), đặt
  lên màn hình bằng node ảnh VQE co giãn theo màn hình, tap được ánh xạ ngược
  về toạ độ 672×960 rồi gọi `qeaf_cal_touch_api` / `qeaf_tp_touch_api` /
  `qeaf_menu_touch`; back gesture đóng hoặc quay lại trang menu con. Theme
  lấy từ palette shell (sáng/tối). Khi bút chì mở chế độ nhập, dialog hiển thị
  `edit_text` + con trỏ, dùng shared OS numeric keypad (`vq_kb_draw_geo`,
  `kb_layout`, trang số + trang `ABC` cho A/P/M, backspace/enter) và gọi
  `qeaf_*_edit_key` để commit vào model. Menu **Phông chữ** (Cài đặt → Hiển
  thị → Tùy chỉnh) dùng cùng `qeaf_menu.h` (`vq_dt_open_font`).
- Vị trí: Cài đặt → Ngày & giờ (xem `docs/ui.md` §15.35, §15.40) và
  Cài đặt → Hiển thị → Tùy chỉnh → Phông chữ. Preview host:
  `SHELL_SCREEN=datetime`, `datetime-date`, `datetime-date-edit`,
  `datetime-time`, `datetime-time-edit`, `datetime-time-wheel`,
  `datetime-tz`, `datetime-tz-more`, `datetime-font`, `font-menu`; test tương
  tác host: `SHELL_DT_TEST=1` → `DATETIME_PICKER_TEST_PASS`.
- Lưu ý kích thước: `qeaf_fonts.h` nhúng toàn bộ blob font (~7,8 MB header),
  nên `nova-shell` tăng từ ~2,2 MB lên ~8,9 MB (xz ~2,58 MB so với ~0,62 MB).
  Boot native còn dư nhiều so với trần bootloader; nếu build lại legacy
  rootfs cần kiểm tra lại trần initramfs LZMA ~29,4 MB.

### `qeaf_render.h`, `backend_soft.h`, `backend_gpu.h` (`org.vqeafengine.render`)

- Interface backend-agnostic; `backend_soft.h` bọc rasterizer RGB565 của
  `qeaf_game3d.h`; `backend_gpu.h` là stub trả `QEAF_RENDER_UNSUPPORTED` vì
  **ABI v9 không có `qeaf_gpu_api`** (module QEN không tự mở GPU/dlopen).
- Mọi đường vẽ cuối cùng vẫn qua `blit_pixels` ABI v6 hoặc buffer RGB565 do
  app sở hữu.

## 4. Dùng trong build OS

`tools/qeaf/make-qen.py` thêm `tools/qeaf/include` bằng `-isystem` (để header
SDK mirror không bị cảnh báo GCC 12/15 biến thành lỗi `-Werror`) và vẫn dùng
`-I <src-dir>` cho mã app:

```sh
cd tools/qeaf
python3 make-qen.py <src-dir> out.qen --arch arm64 --abi 9
python3 make-qen.py <src-dir> out.qen --arch x86_64 --abi 8
bash check-headers.sh
```

Đã kiểm chứng khi sync:

- `bash tools/qeaf/check-headers.sh` → `HEADERS_OK (34 headers, x86_64 +
  arm64)`.
- `make-qen.py` build app mẫu mới của SDK: `visual-feedback-qeapp-native`
  (`x86_64`), `cellular-qeapp-native` và `audiofy-qeapp-native` (`arm64`) —
  đều thành công.
- `bash tools/qeaf/test-host.sh` → `TEST_HOST_RC=0`, gồm `ABI7_OK`,
  `ABI7_PERMISSION_OK`, `ABI8_OK`, `ABI9_OK`, `ABI9_PERMISSION_OK` (đã sửa
  fixture ABI8 copy manifest arm64 của SDK sang `x86_64` cho host test).

**Không cần rebuild rootfs/boot** cho thay đổi này: `tools/qeaf/include/` là
header build-time, không nằm trong `/usr` của rootfs; `qeaf-run`,
`qeaf-verify`, `qeaf-install` và các gói `.vqe` OS không đổi. Không flash.
