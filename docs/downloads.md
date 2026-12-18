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

## 2. Thư viện `browser-download`

Browser dùng crate `tools/browser-rs/crates/browser-download` làm **download
manager** dùng chung, tách khỏi UI và engine:

```rust
pub enum DownloadState { InProgress, Completed, Canceled, Failed }
pub struct Download {
    pub guid: String, pub url: String, pub filename: String, pub path: String,
    pub tab: u64, pub received_bytes: u64, pub total_bytes: u64,
    pub state: DownloadState,
}
pub struct DownloadManager { /* items: Vec<Download> */ }
```

API chính:

| Hàm | Việc |
|---|---|
| `begin(tab, guid, url, filename)` | nhận `downloadWillBegin`; tạo/ cập nhật row (không tua lùi row đã xong) |
| `progress(guid, total, received, state)` | cập nhật byte/trạng thái theo `inProgress`/`completed`/`canceled`/`failed` |
| `complete_file(filename, path, size)` | đồng bộ file đã có trên đĩa (folderscan/ảnh), gộp với row active/completed |
| `cancel_index(idx)` | đánh dấu huỷ và trả `(tab, guid)` để engine gọi `Browser.cancelDownload` |
| `remove_index` / `remove_filename` | xoá row khỏi danh sách |
| `clear_finished()` | bỏ các row đã xong khỏi danh sách (không xoá file) |
| `ordered_indices()` | active trước, rồi completed/canceled mới nhất trước |
| `Download::fraction()/percent()` | tiến trình 0..1 / 0..100% |

Unit test: `cargo test -p browser-download` (5 test: begin/progress/complete,
duplicate guid, folder sync/dedupe, cancel, clear finished).

## 3. Engine: bật download và nhận sự kiện

Browser tạo **hai** đường CDP trong `browser-engine`:

- Page connection (mỗi tab): `Page.enable`, `Page.setDownloadBehavior`.
- Browser-level connection (`Conn::connect_browser`, `/json/version`
  `webSocketDebuggerUrl`): `Browser.setDownloadBehavior` với
  `eventsEnabled: true` — đây cũng là connection gọi `Browser.cancelDownload`.

```rust
// Page (tab)
Page.setDownloadBehavior { behavior: "allow", downloadPath: dl_dir }
// Browser-level
Browser.setDownloadBehavior { behavior: "allow", downloadPath: dl_dir,
                              eventsEnabled: true }
```

Engine chuyển tiếp cả hai họ sự kiện về app:

| Sự kiện CDP | `EngEvent` | Dữ liệu |
|---|---|---|
| `Page.downloadWillBegin` / `Browser.downloadWillBegin` | `DownloadBegin` | `tab, guid, url, filename` |
| `Page.downloadProgress` / `Browser.downloadProgress` | `DownloadProgress` | `tab, guid, total, received, state, path` (Browser có `filePath`) |

- Row được tạo khi nhận `begin`; mọi `progress` cập nhật `received/total` và
  trạng thái. Sự kiện trùng từ Page + Browser được gộp theo `guid` (không toast
  hoàn tất hai lần).
- Khi hoàn tất, `path` ưu tiên `filePath` của Browser; nếu trống thì resolve
  theo `dl_dir/filename` và fallback tên file bị Chromium đổi khi trùng tên.
- Huỷ: app gọi `Browser.cancelDownload { guid }` trên browser-level connection;
  state chuyển `Canceled`, file tạm `.crdownload` do Chromium dọn.
- Đổi thư mục lưu (`App::dl_dir_cycle`) áp lại `Page.setDownloadBehavior` cho
  mọi tab và `Browser.setDownloadBehavior` cho browser connection.

## 4. Đồng bộ thư mục và UI Tải xuống

Ngoài sự kiện CDP, `App::poll_downloads` quét thư mục tối đa 1 lần/giây để bắt
file hoàn tất (kể cả ảnh tải thủ công qua `ctx_save_image`) và gọi
`DownloadManager::complete_file`; nhờ đó file có trước khi app khởi động cũng
được nạp vào danh sách lúc `App::new`.

Màn hình `views::draw_downloads` (`Overlay::Downloads`):

- **Đang tải**: tên file, `đã nhận / tổng · %` (hoặc “Đang tải...”), thanh tiến
  trình accent + knob; nút tròn bên phải gọi `DlCancel(idx)`.
- **Hoàn tất**: dung lượng, chạm row để mở file (`.qeapp`/`.vqea` chạy
  `qeaf-install`), nút tròn bên phải gọi `DlDel(idx)` (xoá file thật + row).
- **Đã huỷ/Lỗi**: hiện trạng thái, nút xoá bỏ row.
- Nút “Xoá khỏi danh sách” (`DlClear`) chỉ bỏ các row đã xong, không xoá file.
- Tối đa 6 row hiển thị; footer hiện thư mục lưu hiện tại.

Luồng áp dụng cho app khác: dùng `browser-download` cho state/UI, gọi
`Browser.setDownloadBehavior` trên browser-level CDP, lắng nghe hai họ sự kiện
`downloadWillBegin`/`downloadProgress`, và gọi `Browser.cancelDownload` để huỷ.
CDP hiện **không** cung cấp pause/resume download (`pauseDownload`/
`resumeDownload` không có trong protocol Chromium 158), nên manager chỉ hỗ trợ
huỷ.

## 5. Bảo mật

- Tên tệp do máy chủ quyết định: chỉ dùng như tên lá (leaf), không ghép vào
  shell, không `..`.
- Không tự chạy tệp tải về; mở bằng app phù hợp qua người dùng.
- Tệp nằm trên `userdata` dạng root-only như phần còn lại của `/opt`.

## 6. Cài đặt gói `.qeapp` / `.vqea`

Tệp tải về có thể là gói ứng dụng QEAF. Cơ chế cài (giống cài APK):

- Công cụ: `/usr/bin/qeaf-install <gói>` (rootfs-overlay) + `/usr/bin/qeaf-verify`
  (C static). Installer xác minh **trước khi giải nén**: ZIP an toàn, HMAC-SHA256
  `SIGNATURE` bắt buộc, Ed25519 `PUBLISHER.SIG` nếu có, manifest/id/version/
  entry/icon/ABI/quyền, arch `arm64` và module `.qen`; `.vqea` kiểm HMAC outer +
  `package.size`/`sha256` và verify inner `.qeapp`; gói x86_64 bị từ chối
  `ARCH_UNSUPPORTED`. Sau đó giải nén vào staging
  `/opt/state/.qeaf-inst.<pid>` trên ext4 (không dùng `/tmp` tmpfs), ghi
  `run.sh`/`app.conf`/metadata ẩn `.qeaf-install` (publisher fingerprint, version,
  chữ ký, quyền, ABI, hash gói), chuyển sang `/opt/apps/<id>` bằng rename/move
  (giữ `data/` cũ, rollback nếu lỗi) và in `INSTALL-OK <id>`. Cập nhật phải cùng
  publisher fingerprint (`SIGNATURE_MISMATCH`) và không hạ version
  (`VERSION_DOWNGRADE`, trừ `--allow-downgrade`). **Không có giới hạn kích thước
  gói hay số entry ở installer/runtime OS**; `read_file` runtime cũng không còn
  trần 32 MiB. Lỗi in `ERROR <CODE> <message>`; trong lúc chạy in `META`, `VERIFY`
  metadata, `PERM`, `STAGE verify|structure|extract|register|finalize`. Files vẫn
  lấy icon cho `.qeapp`/`.vqea` >32 MiB bằng cách stream `unzip -p`.
- Điểm vào từ UI:
  - Ứng dụng Tệp: chạm tệp `.qeapp`/`.vqea` → màn hình cài đặt (`M_INSTALL`)
    hiển thị icon, tên gói, phiên bản, dung lượng, loại gói, thanh tiến trình,
    checklist 5 bước (xác minh chữ ký → kiểm gói/arch → giải nén → đăng ký →
    hoàn tất), thông tin chữ ký/nhà phát triển/quyền; lỗi hiện **màn hình
    "Không thể cài đặt"** kèm mã lỗi, thông báo, nút Đóng/Thử lại; thành công
    hiện màn hình "Đã cài đặt" + nút Xong. Tiến trình đọc trực tiếp từ pipe
    của `qeaf-install` (fork/exec, Huỷ gửi SIGTERM). Icon màn hình cài đặt
    đọc trường `"icon"` trong `manifest.json` (với `.vqea`: đọc
    `manifest.vqea.json` → payload `.qeapp` → `manifest.json`), giải mã
    `assets/icon.rgba` 64×64 BGRA (hoặc PNG dự phòng) đúng kênh màu + alpha;
    màn hình xác nhận/đang cài/đã cài/lỗi dùng icon thật thay cho chữ cái,
    chữ tiêu đề/tên/metadata/checklist/nút lớn hơn (scale 5/4/3).
  - Trình duyệt: danh sách Tải xuống, chạm tệp `.qeapp`/`.vqea` → chạy
    `qeaf-install` nền (`QEAF_INSTALLER=browser`) với màn hình tiến trình/lỗi/
    thành công riêng; lỗi không còn chỉ là toast.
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
