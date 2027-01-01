# SECURITY DESIGN — NovaLinux (violet)

Tài liệu phân biệt rõ **hiện trạng** và **thiết kế đích**. Không có cơ chế
nào dưới mục "đích" được coi là đã hoạt động.

## 1. Hiện trạng (as-is)

### 1.1 Danh tính và đăng nhập

- Toàn hệ chạy **root**. PID 1 là shell script; launcher, browser, qeaf-run
  đều chạy quyền root.
- SSH dropbear bật cổng 22, cho phép root đăng nhập bằng mật khẩu tĩnh
  `novalinux` (hash SHA-512 sinh lúc build). Không có khoá SSH bắt buộc,
  không có fail2ban/giới hạn thử.
- Console ACM `ttyGS0` cũng cho đăng nhập root.
- RNDIS tạo mạng riêng `192.168.42.1/24`, DHCP cấp IP cho PC; người có cáp
  USB coi như có quyền quản trị thiết bị.

### 1.2 Ứng dụng

- QEAF app chạy trong cùng tiến trình `qeaf-run`, cùng UID root, cùng
  filesystem. Không có namespace/seccomp/cgroup.
- Runtime có bảng quyền logic (`ui.display`, `storage.read`,
  `storage.write.app`, `input.receive`, `media.read`, `net.internet`) và
  `request_permission`; đây là **kiểm soát trong runtime**, không phải ranh
  giới kernel. App native khác (launcher/browser/camera) không bị giới hạn.
- ABI v7 thêm ghi file **chỉ** dưới `<app-dir>/data/`; app không thể ghi đè
  `manifest.json`, `run.sh`, `app.conf` hay module. Đường dẫn `..`/absolute/
  backslash và vượt symlink bị từ chối; write tối đa 1 MiB, temp+rename.
  `qeaf-install` giữ `data/` khi cài lại. Đây vẫn là sandbox đường dẫn trong
  cùng UID root, không phải cách ly kernel.
- `.vqea`/`.qeapp` khi cài được `qeaf-install` gọi `qeaf-verify` **trước khi
  giải nén**: ZIP an toàn, HMAC-SHA256 `SIGNATURE` bắt buộc, Ed25519
  `PUBLISHER.SIG` nếu có, manifest/arch/ABI/module/icon/quyền và payload
  `.vqea`; sai thì trả `ERROR <CODE>` và không đổi app cũ. HMAC dùng khoá
  phát triển công khai nên chỉ bảo đảm toàn vẹn/chống sửa tay; Ed25519 xác
  thực danh tính nhà phát hành. Payload không bị mã hoá (mô hình APK).
  `qeaf-run` chạy trực tiếp `.vqea` chỉ kiểm manifest + SHA-256 payload +
  hex signature, không kiểm HMAC/Ed25519; đường cài đặt mới là ranh giới
  xác thực.

### 1.3 Cài đặt và cập nhật

- Store tải `index.txt` và gói qua HTTP từ PC (`192.168.42.2:8000`), kiểm
  `sha256sum -c` rồi cài qua `qeaf-install` (gói `.qeapp`/`.vqea` được
  `qeaf-verify` kiểm HMAC/Ed25519 trước khi giải nén). Index và kênh tải
  chưa có TLS/chữ ký riêng, chưa có rollback.
- Chưa có OTA. Cập nhật hệ thống = flash boot/recovery thủ công.
- Recovery có `flash-image`/`flash-novalinux`: kiểm SHA-256 trước khi ghi,
  đọc lại và so hash sau khi ghi (`VERIFIED`). Chỉ dùng cho `boot`/`recovery`;
  script từ chối phân vùng không tồn tại và giới hạn kích thước.

### 1.4 Bảo vệ hệ thống

- Không có SELinux/AppArmor, không mount `noexec/nosuid` cho `/tmp`.
- `/opt` (userdata) mount rw; app và state nằm chung.
- Không có firewall; `rndis0` và `wlan0` cùng reachable.
- Boot image không được ký/verified boot ở mức OS (bootloader trạng thái
  không thuộc phạm vi tài liệu này).

### 1.5 Face ID và mật mã màn hình khóa

- Có màn hình Cài đặt → Bảo mật → **Face ID & Mật mã** (xem
  `docs/face-id.md`) với mật mã 4 chữ số SHA-256 (`/opt/state/pin_sha256`),
  công tắc mở khóa điện thoại / tự động điền mật khẩu, diện mạo thay thế,
  đổi mật mã, danh sách ứng dụng yêu cầu Face ID và cài đặt truy cập; shell
  khóa ứng dụng và tự mở khóa màn hình khóa theo cấu hình này.
- **Provider thật (khi đủ camera driver):** `nova-faceid` (wrapper của
  `nova-camera --faceid`) dùng UVC camera hoặc lệnh capture camera trước cấu
  hình ở `/opt/state/faceid_capture_cmd`; đăng ký/xác thực thật bằng phát hiện
  vùng mặt màu da + template 20×20 grayscale cosine + kiểm tra chuyển động
  khung hình cơ bản. Đây là **face unlock 2D**, không phải sinh trắc học 3D/IR
  an toàn: template descriptor lưu `/opt/state/faceid_template` (mode 0600,
  chưa mã hoá), chưa có matching trong TEE, liveness chưa chống spoof nâng cao.
- **Máy hiện trạng:** camera trước nội bộ violet chưa có pipeline capture hoàn
  chỉnh nên `nova-faceid status` chưa READY trên máy trừ khi dùng UVC/cấu
  hình capture command; khi đó UI dùng provider mô phỏng (token 64 hex) và
  ghi rõ trên màn hình. Template thật `NOVAFACE` không bao giờ fallback sang
  mô phỏng khi thiếu provider — mật mã luôn là dự phòng. PIN 4 số băm SHA-256
  không muối, chưa giới hạn số lần thử.

### 1.6 Vân tay FPC1020 và Kho bảo mật (`nova-vault`)

- **Vân tay** (xem `docs/fingerprint.md`): cảm biến FPC1020 chỉ nói SPI từ
  TrustZone; `nova-fingerprint` (tên cũ `nova-fptouch`) nạp trustlet `fpctzapp`
  qua `/dev/qseecom`/`/dev/ion` và là tiến trình **duy nhất** sở hữu cảm biến,
  phục vụ enroll/verify/list/remove qua Unix socket `/tmp/nova-fpd.sock`
  (mode 0600, chỉ root — toàn hệ chạy root nên socket không phải ranh giới
  quyền). Template lưu trong DB do TA giữ, xuất/nhập qua lệnh group 4, ghi ra
  `/opt/state/fingerprint/db.bin` (mode 0600, ghi atomic). **Không có
  keymaster/gatekeeper** trong image nên không tạo được HAT token: HAL
  engineering mode tắt kiểm token (`(3,6)=0`). Matching chạy trong TA; kết
  quả verify chỉ là "khớp/không khớp" cho shell/apps làm cổng UI. Một lần xác
  thực vân tay **không** giải mã được khoá của Kho bảo mật (khoá đó bọc bằng
  mật mã, xem dưới). Giới hạn: không có secure-storage thật, không chống
  enrollment giả (không liveness), template ở userdata không được TEE bảo vệ
  ngoài việc chỉ trustlet đọc/ghi qua SPI; người có root đọc được `db.bin`.
- **Kho bảo mật** (`/usr/bin/nova-vault`, nguồn `tools/vault/vault.c`, tự cài
  mật mã — không dùng OpenSSL):
  - Mã hoá **ChaCha20-Poly1305 (RFC 8439)** cho từng đối tượng; SHA-256,
    HMAC-SHA256, HKDF-SHA256, PBKDF2-HMAC-SHA256 (200 000 vòng) tự viết và
    kiểm bằng vector RFC trong `nova-vault selftest`.
  - `key.nvk`: master key 32 B ngẫu nhiên (getrandom) được bọc bằng KEK =
    PBKDF2(mật mã màn hình, salt 16 B, 200 000 vòng); phong bì
    `NOVAKEY1|iters|salt|nonce|ct|tag` với AAD = 40 B đầu. Đổi mật mã →
    bọc lại master bằng salt/nonce mới (`changepin`).
  - `index.nvi`: mục lục id/kích thước/mtime/mime/SHA-256/tên tệp gốc, tất cả
    nằm trong plaintext đã mã hoá (khoá HKDF(master, "nova-vault-index",
    "index"), ghi atomic) — tên tệp không lộ trên đĩa; `list` chỉ in sau khi
    mở khoá.
  - Mỗi tệp: DEK = HKDF(master, salt=id16, "nova-vault-file"); đối tượng
    `objects/<id>.nvo` (header `NOVAENC1|ver|flags|ct_len|nonce` làm AAD),
    ảnh thu nhỏ `thumbs/<id>.nvt` (cùng AEAD, khoá theo id). Tệp nằm trong
    đối tượng gồm đầu tên/mime/kích thước + nội dung gốc.
  - Khi mở khoá, master key được ghi vào `/run/nova-vault/key` (tmpfs, 0600)
    và bản giải mã tạm ở `/run/nova-vault/tmp/`; `nova-vault lock` xoá cả hai.
    Khoá màn hình (mọi đường vào `S_LOCK`) gọi `nova-vault lock`; `destroy`
    chỉ khi kho đang mở và rỗng.
  - `add` mã hoá xong **xoá tệp gốc** (không có tuỳ chọn giữ mặc định);
    `extract`/`open` giải mã ra bản sao (RAM cho `open`, thư mục đích do
    người dùng chọn cho `extract`).
  - **Giới hạn as-is:** mọi thứ chạy root nên tiến trình khác đọc được
    `/run/nova-vault/key` khi kho đang mở; không có chống brute-force mật mã
    (PBKDF2 200k chỉ làm chậm; PIN 4 số ⇒ ≤ 10 000 khả năng — khoá thật phụ
    thuộc độ dài mật mã màn hình), không có hardware-backed key, không có
    audit log thao tác kho, mật mã 4 số dùng chung với `pin_sha256` (SHA-256
    không muối) của màn hình khoá; vân tay chỉ là cổng UI phụ, không mở khoá
    được kho khi kho đang khoá.

## 2. Thiết kế đích

### 2.1 Danh tính và quyền

- Mỗi app có **Application Identity** (`org.novalinux.<id>`) ánh xạ UID/GID
  riêng; thư mục dữ liệu `0700` thuộc UID đó.
- Quyền khai báo trong manifest và được **service manager** cấp phát, không
  chỉ runtime: camera, microphone, location, network, storage.
- File hệ thống và thiết bị chỉ service tương ứng mở; app dùng IPC.
- Không cấp root cho app người dùng; root chỉ cho thành phần hệ thống có
  danh tính riêng.

### 2.2 Cô lập tiến trình

- Namespaces: mount, pid, net (tuỳ app), user.
- seccomp whitelist syscall theo loại app; không `ptrace`, không `mount`.
- cgroup giới hạn RAM/CPU; `/tmp` và thư mục app mount `nosuid,nodev,noexec`
  khi phù hợp.
- IPC qua Unix socket có `SO_PEERCRED`, kiểm tra UID/pid, message có
  version và schema.

### 2.3 Toàn vẹn và nguồn gốc

- Gói `.qeapp`/`.vqea`/native có manifest + SHA-256 + **chữ ký Ed25519**;
  khoá công khai của store nằm trong rootfs (hoặc keystore hệ thống).
- `nova-packaged` từ chối gói không ký/không khớp; `qeaf-run` chỉ nhận gói
  đã qua `nova-packaged` hoặc kiểm chữ ký bằng khoá hệ thống.
- Store dùng HTTPS hoặc kênh USB tin cậy; index cũng được ký.

### 2.4 OTA và rollback

- OTA có: version, hash, chữ ký, kích thước; ghi vào slot/partition phụ nếu
  có; boot thử; nếu fail thì rollback về ảnh tốt đã lưu.
- Trước mọi thao tác ghi phân vùng: xác định phân vùng theo tên, kiểm ảnh,
  SHA-256, sao lưu, xác nhận người dùng, ghi, đọc lại xác minh.
- Không tự động flash; không ghi `modem`, `userdata`, calibration.

### 2.5 Khôi phục

- Recovery độc lập có: factory reset, backup/restore, repair boot, cài update,
  xem log, USB recovery.
- Giữ `restore-lineage` cho tới khi recovery mới được kiểm chứng.

## 3. Lộ trình bảo mật (thứ tự)

1. **Siết truy cập hiện tại (thấp rủi ro):** cho phép tắt mật khẩu tĩnh bằng
   khoá SSH; cảnh báo trong UI; giới hạn store chỉ chạy trên RNDIS.
2. **Danh tính QEAF:** UID riêng + thư mục dữ liệu riêng; vẫn chạy root
   nhưng chuẩn bị cho namespace.
3. **IPC bus + service manager:** socket có peer credential; chuyển Wi-Fi/BT/
   power sang service.
4. **Sandbox QEAF:** user namespace + mount namespace + seccomp; kiểm thử app
   hiện có không bị phá.
5. **Chữ ký gói/Store:** Ed25519 + khoá hệ thống; từ chối gói không ký.
6. **OTA/rollback:** chỉ sau khi có package manager và recovery ổn định.
7. **Verified boot/secure boot:** chỉ khi bootloader cho phép và có kế hoạch
   phục hồi; không thử trên máy đang dùng nếu chưa backup.

## 4. Rủi ro đã biết

- Mật khẩu root công khai trong tài liệu là chấp nhận cho thiết bị dev, không
  chấp nhận cho bản phát hành.
- Store HTTP + SHA-256 chỉ chống hỏng file, không chống giả mạo có chủ đích.
- QEAF chạy root: một app lỗi có thể ghi mọi file, mở mọi thiết bị.
- Chưa có audit log tập trung; log nằm rời `/tmp`, mất khi reboot.
- Chưa có mã hoá dữ liệu người dùng (`/opt`); mất máy = lộ dữ liệu. Kho bảo
  mật (`nova-vault`) chỉ mã hoá những tệp người dùng chủ động đưa vào; phần
  còn lại của `/opt` và toàn bộ `/run/nova-vault/key` khi kho đang mở vẫn
  đọc được bởi bất kỳ tiến trình root nào.
