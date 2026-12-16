# Nhật ký thay đổi — NovaLinux (LinuxViolet)

Tài liệu này ghi thay đổi theo **phiên bản ABI / SDK QEAF** và theo các đợt
cập nhật ứng dụng hệ thống. Ngày theo định dạng `YYYY-MM-DD`.

## Trạng thái hiện tại

| Thành phần | Phiên bản / hỗ trợ |
|---|---|
| LinuxViolet `qeaf-run` | QEAPP native ABI **v2–v8** (truyền bảng v6 cho v2–v6, v7 cho v7, v8 cho v8) |
| VQEAF SDK | **0.1.0** (`VQEAF SDK 0.1.0`) |
| `qeaf-sim.exe` | prebuilt: ABI v6; build từ source (khi có source simulator): tối đa ABI v7 |
| Ảnh boot/recovery mới nhất | `boot-novalinux.music-app.img` / `recovery-novalinux.music-app.img` (xem mục “Bản build”) |

---

## ABI v8 — Dịch vụ hệ thống dùng chung (2026-12-16, SDK 0.1.0)

### Runtime QEAF (`tools/qeaf`)

- `qeaf_app_api_v8` là **superset tương thích ngược** của v7 (bảng v6/v7 giữ
  nguyên byte-for-byte). Kích thước bảng trên arm64: **224 byte** (2×u32
  header + 27 con trỏ).
- 10 callback mới:
  - Clipboard dùng chung: `clip_set_text`, `clip_set_uri`, `clip_set_file`,
    `clip_peek`, `clip_count`, `clip_clear`.
  - Bàn phím hệ thống (IME): `ime_request`, `ime_poll`, `ime_cancel`.
  - Cỡ chữ hệ thống: `font_scale_percent`.
- `qeaf-run` chọn bảng theo `abi_version`: **v8** cho module ABI 8, **v7** cho
  module ABI 7, **v6** cho module ABI 2–6.
- Clipboard dùng `nova-clipboard` (lưu tại `/opt/state/clipboard.d`, tối đa 24
  mục, 4 loại TEXT/FILE/IMAGE/URI). `clip_set_file` cần quyền `storage.read`.
- IME là **overlay cục bộ trong `qeaf-run`** (`qeaf_host.c` + `qeaf-run.c`),
  dùng đúng `nova-kb` (`kb_rows`/`kb_layout`/`kb_hit`/`kb_telex_*`) — không
  dùng Unix socket `/run/nova-ime.sock` cho app QEAF. `qeaf_host_present()`
  vẽ toolbar + phím (hoặc panel clipboard) sau khung hình app; chạm trong vùng
  bàn phím do overlay xử lý, chạm phía trên vẫn trả cho app. TEXT bật Telex VI
  theo `/opt/state/kb_vi`; NUMERIC dùng trang số; PASSWORD không Telex, không
  clipboard, không ghi log. Cần quyền `input.receive`; host headless trả `-1`.
- Toolbar bàn phím hệ thống có nút **Clipboard** mở lịch sử 24 mục
  (`kb_clip_draw/tap/payload` trong `nova-kb.c`); phân trang theo số hàng thật
  và nút `x` đóng. Chỉ TEXT được dán vào bộ đệm IME; PASSWORD/NUMERIC bị chặn.
- `font_scale_percent` đọc `/opt/state/font_scale` và kẹp trong **85–150%**.
- Header C `framework/application_api/qeaf_api.h` / `qeaf_native_abi.h`, wrapper
  `qeaf_os_services.h`, và API Rust `ApiV8` trong `sdk/rust/src/api.rs` đã có
  đủ kiểu dữ liệu và kiểm tra runtime.
- `qen_loader.c`: module được map cố định tại **`0x40000000`**; hỗ trợ
  relocation `ABS64`/`R_X86_64_64` **chỉ trong vùng data** (bảng con trỏ dữ
  liệu), từ chối ABS64 trong code. `read_file` mở rộng trần lên **32 MiB** cho
  WAD/media lớn.

### Ứng dụng hệ thống

- **Music** (`nova-music`, `tools/music/main.c`): giao diện thư viện kiểu
  YouTube Music + màn hình phát full-bleed, Material Icons, mini player, màu
  theo hash bài hát, shuffle/repeat (repeat-one), elapsed time. `nova-music-player`
  (Rust) giữ giao diện player và dùng cover/fallback màu.
- **Gallery** (`nova-gallery`, `tools/gallery/main.c`): giao diện Google
  Photos — lưới 4 cột bo góc, nhóm theo ngày, tab Ảnh/Tìm kiếm/Thư viện,
  viewer tối với yêu thích và thông tin ảnh, Material Icons.
- **Browser** (`nova-browser`, Rust): thanh điều hướng chuyển xuống **đáy**
  (Back/Forward/Search/Tabs/Menu), trang mới nền cam kiểu Vivaldi, tab switcher
  6 thẻ, menu bottom-sheet, sheet Dấu trang/Lịch sử, Material Icons.
- **Download manager**: thêm crate `browser-download` và tích hợp đầy đủ vào
  trình duyệt: `Page/Browser.downloadWillBegin/Progress`, CDP browser-level,
  tiến trình, huỷ (`Browser.cancelDownload`), đồng bộ thư mục, giao diện Tải
  xuống mới (đang tải % + thanh tiến trình + huỷ; hoàn tất mở/xoá; xoá danh
  sách đã xong). Xem [docs/downloads.md](docs/downloads.md).
- **UI kit dùng chung**: `nv_icon(cx, cy, size, rgb, cp)` trong
  `tools/ui-kit/nova-ui.{c,h}` nạp `/usr/share/fonts/MaterialIcons.ttf`
  (`fonts.google.com/icons`), bridge `vui_icon` cho Rust `browser_ui::icon`;
  clipboard nhiều mục, bàn phím hệ thống một nguồn và cỡ chữ hệ thống đã nối
  vào runtime/shell.
- **DOOM QEAPP** (`examples/doom-qeapp-native`): dùng QEN fixed-base
  `0x40000000`, ABS64 data relocations, `read_file` 32 MiB, WAD shareware và
  virtual gamepad.

- **Clipboard & bàn phím dùng chung cho app hệ thống**:
  - `nova-kb`: panel lịch sử clipboard dùng chung cho Files/browser C/browser
    Rust/QEAF; sửa phân trang động (`kb_clip_rows` theo chiều cao panel thật).
  - **Shell VQE 1**: picker clipboard VQE (`screens_chrome.c`) cho Wi-Fi
    (SSID/IP/mask/gateway/DNS) và đổi tên thư mục; mật khẩu Wi-Fi/PIN không có
    nút Clipboard và chặn dán. Toolbar bàn phím VQE hiển thị nút Clipboard.
  - **Files / Browser C**: nút Clipboard trên bàn phím, dán vào ô nhập/editor;
    Files reset picker khi rời mode; browser C dùng chung kho clipboard.
  - **Browser Rust**: long-press văn bản/ô nhập/link/ảnh phát hiện qua JS,
    bôi đen từ hoặc toàn bộ ô nhập, vẽ 2 handle kéo được, menu ngữ cảnh có
    `Dán`; `ctx_sel_start/move/end`, `ctx_paste`, `kb_clip_toggle/action/select`;
    chặn clipboard cho field password/number. FFI `vui_kb_clip_rows`.
  - **`nova-clipboard.c`**: tự tạo `NOVA_STATE_DIR`/`clipboard.d` khi chưa có
    (test host cô lập bằng `NOVA_STATE_DIR`).
- **QEAF runtime v8**: clipboard/IME/font-scale dùng chung; `qeaf_os_services.h`
  được đồng bộ vào `tools/qeaf/include`. `test-host.sh` thêm probe
  `examples/abi8-os-services-qeapp-native` (`ABI8_OK`: clipboard dedup/peek,
  font scale, IME headless trả -1). CodeEditor ABI v8 bỏ bàn phím tự vẽ, dùng
  bàn phím OS, clipboard hệ thống, cỡ chữ hệ thống và long-press handle/menu.
- **Control Center / cử chỉ / phần cứng** (chi tiết [docs/ui.md](docs/ui.md)
  §15.14): viewport clip dưới status bar, layout 2 cột landscape, trả đúng
  màn hình trước đó, threshold/velocity mới, chặn ghost touch; multi-touch
  drop, gesture strip cho browser fullscreen; volume async, brightness clamp,
  torch fallback, BT hard-block, rotation retry/revert, giải phóng DRM buffer.
- **Sửa lỗi phát hiện khi test máy thật (2026-12-16)**: `usb-mode boot` trước
  đây thoát ngay khi mode tether nên sau deep sleep (đã gỡ UDC) USB không trở
  lại. Nay `usb-mode boot` dựng lại gadget tether nếu UDC trống, dừng mọi
  `udhcpd` cũ (applet có comm `busybox-extras`) và xoá lease cũ để Windows
  nhận lại DHCP `192.168.42.2`. Đã rebuild rootfs/boot+recovery, flash qua
  recovery (`VERIFIED`) và kiểm chứng trên violet: unlock/Home, Control Center
  mở/đóng bằng vuốt, slider sáng/âm lượng, theme, đèn pin, xoay 4 hướng,
  Settings + cỡ chữ 100→115→100%, CodeEditor ABI v8 (bàn phím OS gõ `qw`,
  Enter chèn, lưu `.qep`; nhấn giữ Copy `from` vào clipboard dùng chung rồi
  Paste thay từ khác), ABI8 probe (clipboard/font 150%/IME headless), app
  Files vào/thoát bằng home gesture, USB unbind→rebind + DHCP/SSH trở lại.

### Tài liệu

- Thêm/cập nhật: [docs/downloads.md](docs/downloads.md),
  [docs/browser.md](docs/browser.md), [docs/media-libraries.md](docs/media-libraries.md),
  [docs/qeaf.md](docs/qeaf.md), [docs/clipboard.md](docs/clipboard.md),
  [docs/keyboard.md](docs/keyboard.md), [docs/ui.md](docs/ui.md),
  [docs/nova-browser-c-updates.md](docs/nova-browser-c-updates.md).
- Nhật ký này thay cho ghi chú rải rác trong các tài liệu cũ.

---

## ABI v7 — Timer + app-private storage (2026-12-15)

- Thêm `qeaf_app_api_v7`: `write_file`, `list_dir`, `remove_file`, `now_ms`
  (giữ nguyên 15 field v6; v6 nhận bảng v6, v7 nhận bảng v7).
- Export tuỳ chọn `on_tick(handle, now_ms, dt_ms)`; runtime gọi ~16 ms/lần.
- Storage giới hạn trong `<app-dir>/data/`; chặn `..`/absolute/backslash/
  symlink escape; write tối đa 1 MiB, ghi temp + rename; `qeaf-install` giữ
  `data/` khi cài lại.
- `qeaf_time.h` / `qeaf_storage.h`; mẫu
  `examples/abi7-timer-storage-qeapp-native/`.
- `qeaf-sim.exe` prebuilt vẫn **v6-only**; v7 chạy trên `qeaf-run` hoặc
  simulator build từ source.

## ABI v6 — Material UI helpers

- Thêm `measure_text`, `draw_text_ex`, `fill_rounded_rect`, `draw_elevation`
  (tổng 15 field sau các prefix v2–v5).
- Thang chữ Material, vẽ nền glyph theo từng ô, rounded/elevation pixel-identical
  giữa host và máy; canvas logic 720×1560 (landscape 1560×720 qua manifest).

## ABI v5 / v4 / v3 / v2 (tóm tắt tương thích)

- **v5**: `layout_split_weighted` (chia tỉ lệ kiểu flex-grow).
- **v4**: `draw_text_weighted` (trọng lượng nét chữ).
- **v3**: `blit_pixels` RGB565, `read_file_part`.
- **v2**: prefix nền tảng `log_utf8`, `draw_text`, `request_permission`,
  `read_file`, `free`.
- Mọi module v2–v6 vẫn nhận bảng v6 khi chạy trên runtime mới.

---

## Bản build mới nhất (2026-12-16)

| Ảnh / binary | Kích thước | SHA-256 |
|---|---:|---|
| `out/boot-novalinux.music-app.img` | 45.420.544 | `0ccaba55d14d9f9ee881dc32a282ce2620b1746b857a677d599af84dac84949f` |
| `out/recovery-novalinux.music-app.img` | 24.584.192 | `6806caef928a2dcef3be8c5773abc87f9ec01c43ba3dacd7a92c01de76c65706` |
| `/usr/bin/nova-music` (trong initramfs) | 794.736 | `7a602077f59c65e32e12a9e4bbf1a72b1ae54376804bfee19498f01bc27fbeed` |
| `/usr/bin/nova-gallery` (trong initramfs) | 860.304 | `ee056ad941db3a6eff046b2772fb17b6d0c0bb49b83cf7f23ad4d94c9024f13c` |
| `/usr/bin/nova-browser` (trong initramfs) | 1.715.216 | `3031db97c3fb08b22dcc65b3ee569663f3a4b02cf17407cf532d31d7ee86b765` |

Các ảnh `boot-novalinux.*.img` trước đó (`youtube`, `browser-ui`, `gallery-ui`,
`download-manager`, `music-ui`) là mốc lịch sử; ảnh **music-app** ở trên là ảnh
mới nhất và gồm toàn bộ thay đổi ABI v8, download manager, Browser, Gallery,
Music.

**Chưa flash / chưa test trên thiết bị thật** tại thời điểm ghi (không có thiết
bị ADB kết nối). Ảnh chỉ mới được build và kiểm tra initramfs/lzma; cần test
trên máy trước khi phát hành.

Ghi chú 2026-12-16 (sau ảnh music-app): các thay đổi Control Center, clipboard
picker/thanh bàn phím, QEAF ABI v8 overlay và CodeEditor ABI v8 mới được build
và kiểm tra ở mức host/aarch64 (`tools/build-ui.sh`, `tools/qeaf/test-host.sh`,
`tools/shell/preview.sh`) — **chưa đóng gói lại ảnh boot/initramfs và chưa
flash**; cần rebuild image theo `docs/novalinux.md` trước khi test máy thật.
