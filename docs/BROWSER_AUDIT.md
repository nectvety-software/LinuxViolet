# BROWSER AUDIT — Nova Browser (M0)

Ngày audit: 2026-12-13. Phạm vi: `tools/browser-rs` (bản Rust thay thế
`tools/browser` C), engine Chromium trong `/opt/chromeroot`, trạng thái đo
trực tiếp trên Redmi Note 7 Pro ("violet") đang chạy NovaLinux qua RNDIS
`root@192.168.42.1`.

Quy ước (theo yêu cầu của spec):

| Nhãn | Ý nghĩa |
|---|---|
| Implemented | Có mã, build được, hoạt động |
| Partially Implemented | Hoạt động nhưng thiếu phần quan trọng hoặc mới đúng trong phạm vi hẹp |
| Blocked | Có thiết kế/mã nhưng bị chặn bởi môi trường (root, driver, sandbox...) |
| Not Implemented | Chưa có |
| Tested on Device | Đã tận mắt/đo được trên máy, không chỉ suy luận từ build |

Không mục nào được đánh Implemented chỉ vì đã có UI hoặc mockup. Mọi kết quả
dưới đây đến từ `/opt/state/debug/cmd`, `state.txt`, `frame.ppm`, file store
và tiến trình thật trên máy.

## 1. Phương pháp

1. Đọc mã nguồn 4 crate Rust, shim C và các script build.
2. Cross-build `aarch64-unknown-linux-gnu` (+crt-static), deploy qua SSH.
3. Điều khiển app bằng debug channel, đọc `state.txt` sau mỗi bước.
4. Chụp `frame.ppm` (P6 1080×2340) và so sánh pixel để chứng minh render/cuộn.
5. Kiểm tra file store, tiến trình (`ps -o pid,stat,etime,comm`), `pkill`
   Chromium để thử đường lỗi và `retry`.

Bằng chứng tiêu biểu (trích `state.txt`):

```
screen=page tabs=1 active=0 loading=0 engine=ok kb=0 overlay=0
url=https://example.com/ title=Example Domain text= err=
screen=home tabs=1 ... url=about:blank title= text=exam err=      # bàn phím gõ "exam"
screen=overlay3 ...                                               # overlay Dấu trang
screen=overlay5 ... engine=ok                                     # overlay Cài đặt
```

## 2. Kiểm kê chức năng

| # | Chức năng | Trạng thái | Tested on Device | Bằng chứng / ghi chú |
|---|---|---|---|---|
| 1 | Engine Chromium/Blink thật trong chroot, CDP | Implemented | Có | `engine=ok`; mở example.com/Google/Wikipedia; tiêu đề lấy từ `document.title`; Chromium 158.0.8127.107 aarch64 |
| 2 | Render web bằng engine (không vẽ HTML bằng tay) | Implemented | Có | Ảnh screencast JPEG decode → blit; frame pixel trắng/đen đúng trang |
| 3 | Status bar + toolbar + omnibox pill | Implemented | Có | Ảnh chụp pixel; state url/title |
| 4 | Tabs: mới, đóng, chuyển, đếm, khôi phục phiên | Implemented | Có | `tabs=2 active=1` khi New tab; chuyển về tab0; đóng tab1 còn `tabs=1 engine=ok`; mở lại app khôi phục session |
| 5 | NTP: logo, ô tìm kiếm, quick access, gần đây | Implemented | Có | `screen=home`; chạm ô tìm kiếm mở bàn phím (`kb=1`) |
| 6 | Chọn engine trên NTP (Google/Bing/DDG/Brave) | Implemented | Có | Chạm chip đổi `engine=1 → 2`, file `settings` cập nhật, toast tên engine |
| 7 | Omnibox: nhập URL, tìm kiếm, chuẩn hoá, gợi ý | Implemented | Có | Gõ `ex`, gợi ý từ bookmark; chạm gợi ý mở example.com; `to_target()` tách URL/từ khoá |
| 8 | Bàn phím ảo QWERTY + số/ký hiệu + `del` | Implemented | Có | Gõ `exam` → `exa` sau `del`; `text=exap ` sau `p`+space |
| 9 | Back (lịch sử), Reload | Implemented | Có / một phần | Back đưa example.com → about:blank; reload không đổi URL/title, không lỗi. Nút Forward: **Not Implemented** |
| 10 | Stop | Implemented | Chưa có bằng chứng riêng | Có `Page.stopLoading` khi bấm nút; chưa thử với trang tải chậm |
| 11 | Home (cử chỉ) + suspend/resume + phím nguồn | Implemented | Có | Sau cử chỉ home: `ps` cho `nova-browser` trạng thái `T`, shell foreground, `after_app` được shell tiêu thụ; chạm icon resume cùng PID, state còn nguyên; phím 116 thoát sạch, shell không "display init failed" vĩnh viễn |
| 12 | Bookmarks: thêm từ menu, mở, xoá | Implemented | Có (thêm/mở); xoá chưa thử | File `bookmarks` có `https://example.com/	Example Domain`; overlay `overlay=3`, mở row0 điều hướng lại example.com |
| 13 | History: xem, mở, xoá, xoá tất cả | Implemented | Có (xem/mở); xoá chưa thử | `overlay=4`; `history` có facebook/example/wikipedia/youtube; mở từ history hoạt động qua `HistOpen` |
| 14 | Settings: engine, theme, gợi ý, xoá lịch sử/cookie/cache, About, Dấu trang | Implemented | Có | `settings` lưu `engine= theme= suggest=`; About `overlay=6`; lệnh xoá cookie/cache gọi CDP, không crash |
| 15 | Light/Dark/System theo palette spec | Implemented | Có (Dark/System) | `theme=2` cho palette tối (pixel status/toolbar đổi), khôi phục `theme=0` |
| 16 | Cuộn trang (gesture) | Implemented | Có | Wikipedia: md5 ảnh trước/sau khác; chênh trung bình vùng nội dung 34,72/255 |
| 17 | Chạm vào trang (touch → CDP, phát hiện input để mở bàn phím) | Implemented | Chưa có bằng chứng điều khiển form trên trang thật | `Input.dispatchTouchEvent`; nhánh `KbTarget::Page` có trong mã, chưa thử nhập form |
| 18 | Session restore khi mở lại app | Implemented | Có | Session gồm nhiều `url=`; mở lại app khôi phục `tabs`/`active` |
| 19 | Phát hiện engine chết + retry | Implemented | Có | `pkill -x chromium` → `engine=down`, `err=Chromium đã dừng`; `retry` → `screen=startup` rồi `engine=ok`, trang tải lại |
| 20 | Fallback C browser | Giữ nguyên | Có (file) | `/opt/test/nova-browser.c` 1.712.440 byte và bản trong `/root/build/rootfs/usr/bin/nova-browser`; deploy Rust không ghi đè |
| 21 | Downloads (UI + thư mục tải) | Not Implemented | — | Không có mục menu/overlay |
| 22 | PDF viewer | Not Implemented | — | Chromium headless sẽ tải file thay vì hiển thị |
| 23 | Passwords / autofill UI | Not Implemented | — | Dựa vào profile Chromium, không có UI Nova |
| 24 | Incognito | Not Implemented | — | Chưa có target/profile riêng |
| 25 | Quyền theo site (camera/mic/notification) | Not Implemented | — | Chưa có UI cấp quyền |
| 26 | Extensions | Not Implemented | — | Chỉ nghiên cứu |
| 27 | DevTools / developer mode | Not Implemented | — | CDP 9222 chỉ mở localhost, không có UI bật/tắt |
| 28 | Sandbox / site isolation đầy đủ | Blocked | — | Thiết bị root; Chromium `--no-sandbox`. Không thể coi là sandbox thật |
| 29 | GPU acceleration | Blocked | — | Chạy `--disable-gpu`; compositor CPU/SwiftShader |
| 30 | Media (video/DRM/codec) | Partially Implemented | Có (360p, 15/12/2026) | YouTube `m.youtube.com/watch?v=jNQXAC9IVRw`: `readyState=4`, `currentTime` tăng, `640x360`, `paused=false`; ALSA PCM `RUNNING`; hai frame PPM khác hash. 1080p/DRM/Widevine chưa có; software decode + screencast |
| 31 | Benchmark hiệu năng | Not Implemented | — | Không đo chính thức RAM/CPU/FPS |
| 32 | YouTube app mode (chromeless, bottom bar native) | Implemented | Có (15/12/2026) | `NOVA_APP_MODE=youtube`; `history.length=1` ở home, Back không rơi về `about:blank`; watch 640×360 `readyState=4`; Home gesture `SIGSTOP` và resume đúng PID; không có toolbar/omnibox/tab |

## 3. Bảo mật và an toàn

- TLS: để Chromium xác thực; app **không** có cờ bỏ qua chứng chỉ. Thời gian
  hệ thống phải đúng.
- CDP chỉ bind `127.0.0.1:9222`; không lộ qua RNDIS. Bất kỳ tiến trình root
  nào trên máy vẫn điều khiển được engine — chưa có xác thực CDP.
- Store `/opt/state/nova-browser/` chỉ root đọc/ghi; lịch sử/đánh dấu không
  mã hoá.
- Chromium chạy `--no-sandbox` vì root; renderer không được cô lập bằng user
  namespace. Đây là **Blocked** so với yêu cầu sandbox của spec.
- Khi spawn Chromium, app đóng fd 3..1024 để không giữ DRM master; đã kiểm
  chứng shell lấy lại màn hình sau khi app thoát (không còn
  "display init failed" kéo dài).

## 4. Khoảng trống ưu tiên

1. Sandbox/site isolation thật (cần user namespace hoặc chạy non-root) — Blocked.
2. UI Downloads + PDF (tối thiểu: bắt `Page.downloadWillBegin`, lưu
   `/opt/state/Downloads`, danh sách tải).
3. Forward + Stop kiểm chứng trên trang chậm.
4. Quyền theo site và Incognito (profile/target riêng).
5. Benchmark và đo RAM khi mở nhiều tab; giới hạn tab.
6. DevTools toggle trong developer mode (hiện chỉ debug channel nội bộ).
7. Kiểm chứng media/HTTPS với nhiều site thật, mạng yếu.

## 5. Kết luận

Bản Rust đã thay thế hợp lệ cho UI trình duyệt cũ ở mức chức năng cốt lõi:
engine Chromium thật, render trang, tab, omnibox + bàn phím, NTP + chọn
engine, bookmark/history/settings bền vững, cuộn, suspend/resume, khôi phục
phiên và phục hồi khi engine chết — tất cả đã được đo trên máy. Các mục
downloads/PDF/passwords/incognito/quyền site/extensions/DevTools **chưa có**
và sandbox/GPU đang **Blocked**; không được quảng cáo là "tương thích Chrome
đầy đủ". Bản C fallback vẫn được giữ; chưa flash bất kỳ phân vùng nào.
