# NOVA_PACKAGE_MANAGER

`nova-pkg` + `nova-recovery` (giai đoạn E): quản lý gói hệ thống bằng Rust,
không dùng APK, apk-tools hay kho Alpine. Định dạng gói do OS sở hữu:
`.nvpkg`.

## 1. Định dạng `.nvpkg`

Lưu trữ POSIX **ustar** (đọc/ghi bằng code Rust trong `nova-package`, không
crate ngoài):

```
package.nvpkg
├── manifest.toml
├── payload/...                 # file cài vào root, đường dẫn tương đối
├── metadata/files.tsv          # mode<TAB>sha256<TAB>path
└── signature/hmac.sha256       # "<key-id> <hex>"
```

`manifest.toml`:

```toml
[package]
name = "demo-app"
version = "1.0.0"
kind = "application"          # system | application
arch = ["aarch64"]
depends = ["musl"]
conflicts = []
description = "..."
```

- `arch`: bắt buộc có `aarch64`/`arm64` trên thiết bị này.
- `kind = application`: mọi file phải nằm trong `opt/apps/<name>/` (tương
  thích `.qeapp` của QEAF); `system`: file hệ thống, không được đụng
  `/proc`, `/sys`, `/dev`, `/run`.
- Đường dẫn tuyệt đối, `..`, `\` bị từ chối; file trùng giữa hai gói bị từ chối.

## 2. Chữ ký

- HMAC-SHA256 trên blob chuẩn hoá: mọi entry trừ `signature/`, sort theo tên,
  `name\0sha256(data)\n`.
- Keyring: `--keyring DIR` (mặc định `/etc/nova/nvpkg-keys`), file
  `<key-id>.key` chứa hex key.
- `files.tsv` phải khớp payload (đủ, đúng hash); sai một byte là verify lỗi.
- Giới hạn: HMAC là khoá đối xứng (phù hợp máy nội bộ/dev key), chưa phải
  chữ ký công khai Ed25519; chữ ký publisher cho `.qeapp` vẫn do QEAF lo.

## 3. Package database và cài đặt

DB mặc định `/opt/nova/pkg` (override `--db`):

```
installed/<name>.toml     manifest đã cài
files/<name>.tsv          file thuộc gói (mode, sha256, path)
backup/<name>/<version>/   payload + manifest cũ để rollback
log.txt                   nhật ký thao tác
```

- `install`: verify chữ ký + danh sách file + kiến trúc → kiểm tra
  dependency đã cài → kiểm tra conflict/tên file trùng → backup bản cũ (nếu
  upgrade) → ghi file atomic (`tmp` + `rename`, giữ mode) → ghi DB.
- `remove`: từ chối nếu gói khác đang phụ thuộc; chuyển file vào backup trước
  khi xoá khỏi root; `--purge` xoá luôn backup.
- `rollback`: phục hồi backup gần nhất (kể cả sau remove).
- `verify`: so hash toàn bộ file thuộc các gói đã cài.

## 4. CLI

```sh
nova-pkg [--root R] [--db D] [--keyring K] install FILE
nova-pkg ... upgrade FILE
nova-pkg ... remove NAME [--purge]
nova-pkg ... rollback NAME
nova-pkg ... list
nova-pkg ... info NAME
nova-pkg ... verify
nova-pkg ... inspect FILE
nova-pkg build DIR -o FILE --key HEX --key-id ID
```

`--root`/`--db`/`--keyring` cho phép test hoàn toàn trong thư mục tạm; mặc
định trên thiết bị là `/`, `/opt/nova/pkg`, `/etc/nova/nvpkg-keys`.

## 5. Recovery (`nova-recovery`)

Thư viện `nova-recovery` có thêm (bên cạnh model lệnh flash-image/
flash-novalinux/list-parts/restore-lineage):

- `backup_dir`: sao chép cây cấu hình + `manifest.tsv` (sha256).
- `restore_dir`: kiểm tra hash từng file rồi (tuỳ chọn `--apply`) phục hồi.
- `integrity_check`: đối chiếu manifest với một root.
- `partitions`: đọc `/proc/partitions`.
- `log_recovery`: ghi log có timestamp.

CLI:

```sh
nova-recovery list-parts
nova-recovery backup --from /opt/state --to /opt/backups/nova-recovery
nova-recovery restore BACKUP --to / --apply
nova-recovery verify --root / --manifest FILE
nova-recovery log "message" [--file PATH]
nova-recovery plan flash-image boot /tmp/boot.img <sha> -y
```

`plan` chỉ in model lệnh; **không** mở block device. Giao diện recovery Alpine
hiện tại vẫn giữ nguyên cho tới khi bản Rust được kiểm chứng.

## 6. Kiểm thử

- `cargo test --workspace --target x86_64-unknown-linux-gnu` → pass:
  SHA-256/HMAC vector chuẩn, tar roundtrip/truncation, manifest, chữ ký,
  tamper detection, install/list/verify/upgrade/rollback/remove, conflict,
  dependency, kiến trúc, đường dẫn nguy hiểm, backup/restore/integrity.
- `native/tests/package_smoke.sh` → **NOVA_PKG_SMOKE_PASS**: build gói ký bằng
  CLI, cài vào root+DB tạm, list/info/verify, từ chối sai key, remove rồi
  rollback, verify lại.
- Cross-build aarch64 musl: `nova-pkg` 456.784 B, `nova-recovery` 380.056 B
  (manifest `alpine_packages=none`).

## 6.1 Trình cài đặt ứng dụng `.qeapp` (Rust)

`nova-app` (`native/crates/nova-package/src/bin/nova-app.rs`) là CLI quản lý
ứng dụng bằng Rust, không dùng `unzip`, `sha256sum` hay BusyBox:

- Đọc ZIP bằng code Rust (`zip.rs` + `inflate.rs` DEFLATE + CRC32 tự viết),
  từ chối entry traversal/tuyệt đối/ZIP64/trùng tên.
- Xác minh `SIGNATURE` HMAC-SHA256 đúng thuật toán `qeaf-verify.c`
  (`VQEAF-QEAPP-V1\0` + từng entry `name\0u32le(size)+data`), đọc
  `manifest.json` bằng JSON parser Rust, kiểm tra id/version/entry/icon/ABI
  2–10/kiến trúc arm64.
- Giải nén vào staging trên ext4, ghi `app.conf`, `run.sh`, metadata
  `.qeaf-install`, hoán đổi atomic và **giữ `data/`** của app qua cập nhật;
  từ chối hạ cấp trừ `--allow-downgrade`.
- Lệnh: `nova-app verify FILE`, `install FILE`, `list`, `info ID`, `remove ID`
  (`--root` để test trong thư mục tạm).

Nova Files gọi `qeaf-install <FILE>` qua protocol dòng `META`, `VERIFY`,
`STAGE`, `ERROR` và `INSTALL-OK`. Binary Rust này được stage tại
`/usr/bin/qeaf-install` trong Nova Native; nó cài `.qeapp` và `.vqea`, kiểm
tra HMAC/payload, áp dụng chính sách chữ ký publisher khi cập nhật và giữ
`data/` của ứng dụng. Installer cũng giữ `QEAF_INSTALLER=preload` để ghi dấu
ứng dụng hệ thống như script cũ. Khi `qeaf-verify` có trong ảnh GUI, installer
dùng nó để xác minh metadata publisher; nếu không có, xác minh
HMAC/manifest/payload bằng thư viện Rust.

## 7. Giới hạn & rollback

- Chưa có kho gói từ xa/HTTP, chưa có version constraint ngoài tên, chưa có
  prompt xác nhận tương tác, chưa nối vào boot/init.
- HMAC dùng khoá chia sẻ; danh sách keyring phải do người dùng quản lý.
- Gói `.qeapp`/`.vqea`/QEAF cài bằng `qeaf-install`; `.nvpkg` dành cho thành phần
  hệ thống.
- Không đụng máy thật trong giai đoạn E. Rollback: `git checkout main`;
  `native/` độc lập với rootfs đang chạy.
