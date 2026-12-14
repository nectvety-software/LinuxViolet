# Tải xuống (Downloads) cho ứng dụng trên NovaLinux

Tài liệu cho người phát triển app muốn có tính năng tải tệp giống
`nova-browser`. Toàn bộ dữ liệu người dùng nằm trên phân vùng `userdata`
(`/opt`, ext4 nhãn `nova-store`) nên sống qua reboot.

## 1. Vị trí lưu

| Đường dẫn | Dùng khi |
|---|---|
| `/opt/state/<app>/Downloads` | Mặc định của app: dữ liệu riêng của app, không lẫn tệp app khác |
| `/opt/state/Downloads` | Thư mục chia sẻ giữa các app (người dùng chọn trong Cài đặt) |

Quy ước trong browser (`tools/browser-rs`):

- `browser-core::DL_DIRS` khai báo các lựa chọn (`App data`, `Chung`).
- Lựa chọn lưu ở `settings` (`download_dir=`) trong `Store`, đọc/ghi bằng
  `Store::load()` / `save_settings()`.
- Tạo thư mục bằng `mkdir -p` (browser gọi `fs::create_dir_all` lúc khởi động).

Nếu app chạy trong **chroot Chromium** (`/opt/chromeroot`), đường dẫn phải
tồn tại **bên trong chroot**: `/opt/state` được bind vào chroot bởi
`chromium_cmd()` trong `tools/browser-rs/crates/browser-engine/src/lib.rs`
(`mountpoint -q $M/opt/state || mount --bind /opt/state $M/opt/state`).
Đừng trỏ download vào `/tmp` hay thư mục ngoài chroot - tệp sẽ mất hoặc không
mở được từ app.

## 2. App dùng Chromium (CDP)

Ngay sau khi mở tab (browser gọi trong `start_screencast`):

```rust
let _ = conn.call_t(
    "Page.setDownloadBehavior",
    json!({ "behavior": "allow", "downloadPath": dir }),  // dir = /opt/state/...
    1500,
);
// Chromium mới hơn: Browser domain (Page.setDownloadBehavior bị bỏ)
let _ = conn.call_t(
    "Browser.setDownloadBehavior",
    json!({ "behavior": "allow", "downloadPath": dir, "eventsEnabled": true }),
    1500,
);
```

- Đổi vị trí lưu thì gọi lại hai lệnh trên với `dir` mới (browser làm trong
  `App::dl_dir_cycle`).
- Chromium ghi tệp tạm `.crdownload` rồi đổi tên khi xong - bỏ qua tệp có hậu
  tố này khi liệt kê.

## 3. Phát hiện tệp mới và thông báo

Chưa có download manager chung, nên app quét thư mục (browser:
`App::poll_downloads`, tối đa 1 lần/giây):

```rust
let names: Vec<String> = list_downloads(&dir).into_iter().map(|(n, _)| n).collect();
for n in &names {
    if !self.known.contains(n) { self.toast(&format!("Đã tải xuống: {}", n)); }
}
self.known = names;
```

Lưu danh sách đã biết lúc khởi động để không thông báo lại tệp cũ.

## 4. UI liệt kê

Mẫu trong browser (`views::draw_downloads`, overlay `Overlay::Downloads`):

- Mỗi dòng: icon, tên tệp (truncate theo bề rộng), kích thước (`KB`/`MB`),
  nút × để xoá.
- Sắp xếp mới nhất trước (dùng `mtime`).
- Nút × gọi `fs::remove_file` - kiểm tra lại đường dẫn là tệp con của thư mục
  tải xuống, không nối chuỗi tên từ mạng vào lệnh shell.
- Menu/Cài đặt có mục mở danh sách và mục đổi vị trí lưu.

Ứng dụng Tệp (`nova-files`) có tab **Tải xuống** trong thanh điều hướng
(đọc thư mục lưu từ cài đặt của browser) và tự ghim các thư mục tải xuống vào
mục Yêu thích (`seed_download_fav` trong `tools/files/main.c`) để người dùng
mở tệp ngay.

## 5. Bảo mật

- Tên tệp do máy chủ quyết định: chỉ dùng như tên lá (leaf), không ghép vào
  shell, không `..`.
- Không tự chạy tệp tải về; mở bằng app phù hợp qua người dùng.
- Tệp nằm trên `userdata` dạng root-only như phần còn lại của `/opt`.

## 6. Cài đặt gói `.qeapp` / `.vqea`

Tệp tải về có thể là gói ứng dụng QEAF. Cơ chế cài (giống cài APK):

- Công cụ: `/usr/bin/qeaf-install <gói>` (rootfs-overlay). Nó giải nén gói
  (busybox `unzip`), đọc `manifest.json` (`id`, `name`, `version`, `entry`),
  kiểm tra id an toàn, chép payload vào `/opt/apps/<id>`, tạo `run.sh` +
  `app.conf`, và in `INSTALL-OK <id>` khi xong. Trong lúc chạy nó in
  `META version=… size=… type=…` và `STAGE verify|structure|extract|register|finalize`
  để UI hiển thị tiến trình.
- Điểm vào từ UI:
  - Ứng dụng Tệp: chạm tệp `.qeapp`/`.vqea` → màn hình cài đặt (`M_INSTALL`)
    hiển thị icon, tên gói, phiên bản, dung lượng, loại gói, thanh tiến trình,
    checklist 5 bước và nút Huỷ/Cài đặt; tiến trình đọc trực tiếp từ pipe của
    tiến trình `qeaf-install` (fork/exec, Huỷ gửi SIGTERM).
  - Trình duyệt: danh sách Tải xuống, chạm tệp `.qeapp`/`.vqea` → chạy
    `qeaf-install` (Rust `Command`) và toast "Đã cài đặt ứng dụng".
- App mới xuất hiện ở launcher sau khi shell quét lại `/opt/apps` (khi đóng
  app đang mở hoặc về Home).
- Không truyền tên tệp vào shell mà không kiểm tra: từ chối tên có `'`,
  xuống dòng; giữ nguyên tên lá.

## 7. Âm lượng dùng chung

Mọi app nên dùng overlay âm lượng của hệ điều hành trong `nova-ui`
(`tools/ui-kit/nova-ui.h`) thay vì tự vẽ:

```c
if (ev == NV_EV_KEY || ev == NV_EV_KEYUP)
    if (x == 114 || x == 115)
        nv_volume_key(x, ev == NV_EV_KEY);
...
if (nv_volume_tick()) { /* cần vẽ lại */ }
...
nv_volume_draw();   /* vẽ cuối cùng, trước khi present */
nv_wait(nv_volume_holding() ? 20 : 120);
```

Mức âm lượng lưu ở `/opt/state/volume` và được `/usr/bin/volume-set` áp vào
softvol master của PCM mặc định (`/etc/asound.conf`), gain PA tai nghe
WCD937x và gain voice/VoIP khi có cuộc gọi. Nhờ vậy thanh âm lượng hoạt động
như thanh âm lượng của hệ điều hành, không chỉ trong trình duyệt.
