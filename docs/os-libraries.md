# Thư viện thành phần UI hệ điều hành (`.vqe`)

Status bar, bàn phím hệ thống, clipboard, cử chỉ điều hướng, UI core, bộ máy
cuộn màn hình và Home Indicator/safe area của NovaLinux được tách thành **các
thư viện thành phần riêng** theo định dạng
`.vqe` (VQE format 1), dùng chung bởi shell, mọi ứng dụng hệ thống, Browser
Rust/C, Music/Video và runtime QEAF (`qeaf-run`) — nhờ đó ứng dụng cài ngoài
(`.qeapp`) cũng dùng đúng status bar, bàn phím và clipboard của OS.

## 1. Danh sách gói

Nguồn chuẩn nằm ở `tools/ui-kit/`; script `tools/vqe-os/vqe_os.py` đóng gói
mỗi thành phần thành `.vqe` (`manifest.vqe.json`, `checksums.sha256`,
`include/`, `src/`, `lib/*.a`, `docs/`), kèm bundle tổng:

| Gói (.vqe) | id | Phụ thuộc | Nội dung / API chính |
|---|---|---|---|
| `novalinux-home-indicator-0.1.0.vqe` | `org.novalinux.home-indicator` | — | `nova-home-indicator.h/.c`: pill overlay đáy tự tương phản (`nv_hi_draw_fb`), safe area (`nv_hi_default_safe_bottom`), hình học dp/xoay (`nv_hi_metrics`), máy trạng thái cử chỉ đáy (slop, HOME/RECENTS/PREV_APP/NEXT_APP) |
| `novalinux-clipboard-0.1.0.vqe` | `org.novalinux.clipboard` | — | `nova-clipboard.h/.c`: lịch sử clipboard bền (`/opt/state/clipboard.d`, TEXT/FILE/IMAGE/URI, 24 mục, dedup) |
| `novalinux-gesture-0.1.0.vqe` | `org.novalinux.gesture` | home-indicator | `nova-gesture.h/.c`: nhận diện cử chỉ Home/Recents/Back/Control Center + Next/Prev app trên thanh đáy, vùng kích hoạt theo rotation |
| `novalinux-volume-0.1.0.vqe` | `org.novalinux.volume` | — | `nova-volume.h/.c`: trạng thái âm lượng trung tâm 4 luồng (Media/Chuông/Báo thức/Cuộc gọi), seq event, routing marker, mute/DND, áp mixer qua `/usr/bin/volume-set`; HUD/CC/app dùng chung |
| `novalinux-alert-0.1.0.vqe` | `org.novalinux.alert` | volume | `nova-alert.h/.c`: điều khiển riêng chuông/thông báo & báo thức (tone/WAV/MP3 qua PCM `ring`/`alarm` + `RingMaster`/`AlarmMaster`), loop/stop/DND, volume riêng giữ `selected`, sound spec bền |
| `novalinux-media-volume-0.1.0.vqe` | `org.novalinux.media-volume` | volume | `nova-media-volume.h/.c`: volume riêng cho Nhạc/Video — central Media level, marker active, software gain PCM S16 có ramp qua PCM `mediaplay` (mpg123 `VOLUME`, C/Rust player hook) |
| `novalinux-ui-0.1.0.vqe` | `org.novalinux.ui` | gesture, volume, home-indicator | `nova-ui.h/.c`: DRM/KMS + evdev, theme, fill/rrect, text Roboto + Material Icons, volume HUD, xoay, prefill nền theme + `nv_splash_draw()` cho frame khởi động rẻ |
| `novalinux-statusbar-0.1.0.vqe` | `org.novalinux.statusbar` | ui | `nova-status.h/.c`: clock/Wi-Fi/sóng/pin, `nv_batt_capacity()` (OCV bù IR), `nv_batt_glyph_cp()`, `nv_batt_color()`, `nv_sb_accent()`, `nv_status_bar()` |
| `novalinux-keyboard-0.1.0.vqe` | `org.novalinux.keyboard` | ui, clipboard | `nova-kb.h/.c`: layout bàn phím, Telex tiếng Việt, thanh công cụ (chữ lớn + icon font DEL/GO/SHIFT + trạng thái mic), panel lịch sử clipboard; `nova-kb-voice.h`: client nhập bằng giọng nói (helper `/usr/bin/nova-kb-voice`) |
| `novalinux-scrolling-0.1.0.vqe` | `org.novalinux.scrolling` | — | `nova-scroll.h/.c`: touch slop/khóa trục, cộng dồn delta + clamp, hủy fling khi chạm, guard/nested scroll, reflow giữ anchor, fling hàm mũ + overscroll đàn hồi, VSync pacer 60/120 Hz, `work_allowed`, culling/tái sử dụng view |
| `novalinux-flashlight-0.1.0.vqe` | `org.novalinux.flashlight` | — | `nova-flashlight.h/.c`: port `drv-power::flashlight` (PM6150L) qua LED class; 3-bit level, Torch/Flash loại trừ lẫn nhau, bật `led:switch_0|1`, derate nhiệt `pm6150l-tz` 1000/500/200 mA tại 60/80 °C, fault OPEN/SHORT/DROOP, fallback `white`; dùng chung shell/CC/khóa/`nova-hw torch` |
| `novalinux-osui-0.1.0.vqe` | `org.novalinux.osui` | 11 gói trên | bundle chứa cả 11 gói thành viên (tiện resolve một lần) |

- Archive `lib/libnova-*.a` là static arm64 (`aarch64-linux-gnu`) dựng từ đúng
  nguồn C trong gói với `-Os -ffunction-sections -fdata-sections`,
  `-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0` (dùng được cho cả app glibc-static,
  browser/music Rust gnu và video musl-dynamic như trước đây).
- Header `nova-status.h` đã tách khỏi `nova-ui.h`; mọi file gọi API status bar
  include trực tiếp `nova-status.h`.
- Mỗi header có macro phiên bản (`NOVA_UI_COMPONENT_VERSION`,
  `NOVA_STATUS_COMPONENT_VERSION`, `NOVA_KB_COMPONENT_VERSION`,
  `NOVA_CLIPBOARD_COMPONENT_VERSION`, `NOVA_GESTURE_COMPONENT_VERSION`,
  `NOVA_VOLUME_COMPONENT_VERSION`, `NOVA_ALERT_COMPONENT_VERSION`,
  `NOVA_MEDIA_VOLUME_COMPONENT_VERSION`, `NOVA_SCROLL_COMPONENT_VERSION`,
  `NOVA_HOME_INDICATOR_COMPONENT_VERSION`, `NOVA_FLASHLIGHT_COMPONENT_VERSION`).

## 2. Pack / verify / resolve / cài vào rootfs

```sh
# Đóng gói + đồng bộ sang thư viện VQEAFEngine
python3 -I tools/vqe-os/vqe_os.py pack \
    --out out/vqe \
    --sync-dir /mnt/d/desktop-webapps/VQEAFEngine/libs/novalinux-osui/vqe
python3 -I tools/vqe-os/vqe_os.py verify out/vqe/*.vqe

# Kiểm chứng bằng công cụ VQEAFEngine (cùng định dạng VQE format 1)
python3 -I /mnt/d/desktop-webapps/VQEAFEngine/sdk/tools/vqe.py verify out/vqe/*.vqe
python3 -I /mnt/d/desktop-webapps/VQEAFEngine/sdk/tools/vqe.py resolve \
    out/vqe/novalinux-osui-0.1.0.vqe out/vqe-resolve --repo out/vqe
```

`build/make_rootfs.sh` tự chạy `pack` → `resolve` vào `/root/build/vqe-osui` →
`install-rootfs` chép toàn bộ `.vqe` + `installed.json` vào
`/usr/share/vqe/` của rootfs. Sau đó:

- **Mọi app C hệ thống + browser C + VQE shell** biên dịch với
  `-I /root/build/vqe-osui/include`, link
  `-Wl,--start-group libnova-keyboard.a libnova-status.a libnova-ui.a libnova-gesture.a libnova-home-indicator.a libnova-clipboard.a libnova-volume.a libnova-alert.a libnova-media-volume.a libnova-scroll.a libnova-flashlight.a -Wl,--end-group`
  thay vì biên dịch lại `tools/ui-kit/*.c`.
- **`qeaf-run`** (`tools/qeaf/build.sh`) khi có `NOVA_VQE_UI_ROOT` link cùng
  bộ archive trên; vì status bar, bàn phím overlay và clipboard của app QEAF
  (`qeaf_host.c`) đều đi qua `qeaf-run`, **mọi `.qeapp` cài ngoài tự động
  nhận bản UI mới nhất của OS khi runtime được cập nhật**.
- **Rust music player / video player** (`tools/media-rs`,
  `tools/media-rs/crates/nova-ui-rs/build.rs`): khi `NOVA_VQE_UI_ROOT` được
  set, `vui.c` được biên dịch với `include/` của package và toàn bộ object
  trong 11 archive OS được gộp vào `libvui.a`; không còn copy UI-kit C vào từng
  binary Rust. Không có biến này (build host/standalone) thì fallback biên
  dịch trực tiếp `tools/ui-kit/*.c` như cũ.
- `/usr/share/vqe/installed.json` ghi id, version, kind, sha256, kích thước và
  danh sách symbol/header của từng package đang cài — dùng để đối chiếu bản
  chạy trên máy với SDK.

**Khi cập nhật UI:** sửa `tools/ui-kit/*` (nguồn chuẩn duy nhất) → rebuild
rootfs (`make_rootfs.sh` pack lại `.vqe`, resolve và link lại toàn bộ app/shell/
qeaf-run cùng một phiên bản) → flash/khôi phục rootfs. Vì external QEAF app
không mang bản sao status bar/keyboard/clipboard riêng, chúng đồng bộ ngay với
runtime; app hệ thống đang chạy sẵn giữ inode cũ tới khi mở lại/reboot.

## 3. Đồng bộ VQEAFEngine

- `VQEAFEngine/libs/novalinux-osui/vqe/` chứa bản sao 11 gói component +
  bundle + `SHA256SUMS.txt` (cùng hash với `LinuxViolet/out/vqe/`).
- `VQEAFEngine/sdk/tools/vqe.py pack` tự chép các gói này vào `dist/vqe/`,
  thêm 11 gói component vào bundle `vqeafengine-libraries-0.1.0.vqe` (42 payload
  gồm 31 QEAF + 11 OS component, tổng 44 gói trong `dist/vqe/`), và verify
  consumer.
- `VQEAFEngine/sdk/simulator/win32/{include,src}` được đồng bộ
  `nova-ui.h`, `nova-status.h`, `nova-kb.h/.c`, `nova-clipboard.h`,
  `nova-gesture.h`, `nova-volume.h`, `nova-alert.h`, `nova-media-volume.h`,
  `nova-scroll.h`, `nova-home-indicator.h`, `nova-flashlight.h` và stub helper pin `nv_batt_glyph_cp/color/sb_accent`;
  `qeaf-sim.exe` biên dịch/link lại thành công với bộ nguồn mới.
- Lệnh sync nhanh (đã tích hợp trong `vqe_os.py pack --sync-dir` ở trên):
  ```sh
  cp out/vqe/*.vqe out/vqe/SHA256SUMS.txt \
     /mnt/d/desktop-webapps/VQEAFEngine/libs/novalinux-osui/vqe/
  ```

## 4. Kiểm thử đã chạy

- `vqe_os.py pack` → 12 gói (11 component + bundle); `vqe_os.py verify` OK.
- `VQEAFEngine/sdk/tools/vqe.py verify out/vqe/*.vqe`: cả 12 gói OK
  (home-indicator/clipboard/gesture/statusbar/keyboard/volume/alert/media-volume/scrolling/flashlight 6 entries, ui 9, bundle 14).
- `vqe.py resolve out/vqe/novalinux-osui-0.1.0.vqe`: 11 package, link order
  `home-indicator → clipboard → gesture → volume → alert → media-volume → ui → statusbar → keyboard → scrolling → flashlight`, đủ include/lib/docs.
- `VQEAFEngine/product/vqeafengine/test_vqe_packages.py`: **22/22 test qua**
  (pack 44 gói, bundle chính 42 payload, gồm
  `test_novalinux_osui_packages_ship_components_and_bundle`).
- `build/make_rootfs.sh` rc=0: mọi app C, shell, browser Rust, music-player,
  video-bin, livewall-bin và `qeaf-run` link từ package đã resolve; rootfs chứa
  `/usr/share/vqe/*.vqe` + `installed.json`.
- Simulator Windows `qeaf-sim.exe` link thành công bằng zig
  `-target x86_64-windows-gnu` với các header/source đã sync.

## 5. Thêm thành phần UI mới

1. Thêm `.c/.h` vào `tools/ui-kit/` (header riêng, không nhét vào `nova-ui.h`).
2. Khai báo package trong `source_specs()` của `tools/vqe-os/vqe_os.py`
   (headers, sources, copy, docs, lib, components, deps) và thêm vào bundle
   `make_bundle` nếu muốn resolve chung.
3. Cập nhật include/liên kết trong `make_rootfs.sh`/`build.sh` nếu app cần;
   thêm package vào test list nếu đổi số lượng gói trong VQEAFEngine.
4. Chạy `pack --sync-dir ...`, `verify`, `resolve`, test VQEAFEngine và rebuild
   rootfs.
