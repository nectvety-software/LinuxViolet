# Kế hoạch triển khai VQEAF Container Format v1.0

Đặc tả: `docs/VQEAF_CONTAINER_FORMAT.md`. Nguyên tắc: không phá định dạng đang
chạy (ABI v2-v12 và các `.qeapp`/`.vqea`/`.vqe` hiện có), làm từng phase có
test và golden file trước khi chuyển.

## Phase 0 - Nền tảng chung (header)

- Repo: cả hai.
- Việc: tạo `qeaf_container.h` (magic `VQFA`, `type_id`, layout 64 B header +
  64 B trailer, flags, mã lỗi, helper `get_u16le/get_u32le/get_u64le/put_*`
  dùng `memcpy` - an toàn strict-alignment).
- Test: compile freestanding cả x86_64 và aarch64; unit test helper endian.
- Xong: header mirror byte-for-byte giữa VQEAFEngine và LinuxViolet
  (`tools/qeaf/include`).

## Phase 1 - Rust parser/validator (`crates/qeaf-format`)

- Việc: module `container.rs`: `Container::parse(&[u8])`, kiểm magic,
  `header_crc32`, `format_major`, `type_id`, manifest JSON/CBOR, entry table,
  trailer (`payload_crc32`, `archive_sha256`, `trailer_crc32`), chế độ legacy.
- Test: header hợp lệ, CRC sai, tệp ngắn, manifest quá lớn, entry chồng lấn,
  path traversal, trailer lệch cuối, legacy fallback, `type_id` sai.
- Xong: `cargo test -p qeaf-format` xanh; không đổi các API cũ.

## Phase 2 - Writer/CLI (Python)

- Việc: `sdk/compiler/qen.py`, `sdk/qeapp/package.py`, `sdk/cli/vqea.py` ghi
  header/trailer v1.0, manifest `spec: vqeaf/1.0`, `target`, `variants`,
  `entries` với sha256; cờ `--legacy` để tạo tệp cũ phục vụ test tương thích.
- Test: golden file (hash cố định) cho 3 loại; đọc lại bằng Rust parser.
- Xong: `qeaf validate` nhận cả tệp mới và tệp cũ.

## Phase 3 - OS loader (LinuxViolet)

- Việc: `tools/qeaf/src/qen_loader.c` đọc header chuẩn (fallback đường cũ khi
  không có magic), kiểm CRC/hash theo stream; `qeaf-verify.c` cập nhật.
- Test: `tools/qeaf/test-host.sh` (ABI cũ vẫn chạy), tệp legacy vqe.
- Xong: mọi `.qeapp` cũ trên máy vẫn nạp được; tệp mới v1.0 nạp qua cùng
  loader.

## Phase 4 - Runtime selection & hardware target

- Việc: `qeaf-run.c` chọn variant theo `target.cpu/gpu/memory/io`, fallback
  native → `.vqe` bytecode → software renderer; trả mã lỗi `SAI_ARCH`,
  `SAI_GPU_FORMAT`, `THIEU_RAM`.
- Test: app multi-variant trên host; thiếu RAM giả lập; GPU backend fail →
  fallback.
- Xong: chạy trên máy thật với app v1.0, GPU helper sẵn có.

## Phase 5 - `.vqea` đa profile và tối ưu dung lượng

- Việc: asset theo profile (`hdpi`, `xhdpi`, `arm64`, `gles`, `vulkan`) +
  `stream: true`; lọc profile khi cài (`--profiles`).
- Test: gói thử với 2 profile; cài lọc làm giảm dung lượng; đọc stream từng
  phần qua `read_file_part`.
- Xong: so sánh dung lượng trước/sau trên thiết bị.

## Phase 6 - Ký số & delta patch

- Việc: Ed25519 tại `signature/ed25519.sig` ký `archive_sha256`; delta patch
  (`flags.DELTA`, `base_sha256`) với xác thực base trước và hash kết quả sau.
- Test: sai chữ ký bị từ chối; patch từ base đúng; patch hỏng bị từ chối.

## Phase 7 - Tích hợp & tài liệu

- Mirror header, cập nhật `docs/qeaf.md`, `README`, CHANGELOG, snapshot.
- Test tổng: host + máy thật + `qeaf validate` cả arm64/x86_64.

## Rủi ro & giảm thiểu

| Rủi ro | Giảm |
|---|---|
| Làm hỏng app cũ | Phase 3 giữ nguyên loader cũ cho tệp không có magic mới; test trên máy |
| JSON manifest quá lớn cho RAM thấp | Giới hạn 1 MiB, hỗ trợ CBOR, hash theo stream |
| Alignment khác nhau giữa driver | Không cast struct, dùng helper byte-wise |
| Flash hỏng | recovery + backup `D:\backups\...` |

## Thứ tự chạy (mỗi phiên một phase)

`P0 → P1 → P2 → P3 → P4 → P5 → P6 → P7`, dừng báo cáo sau mỗi phase đạt test.
