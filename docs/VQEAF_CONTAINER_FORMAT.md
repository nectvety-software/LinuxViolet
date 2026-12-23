# VQEAF Container Format v1.0

Đặc tả chung cho họ container VQEAF: `.qeapp`, `.vqea`, `.vqe`.
Tất cả số nguyên **little-endian**, mọi trường đọc bằng helper byte-wise
(`memcpy`/`get_u32le`), **không bao giờ cast struct C lên buffer** (kiến trúc
strict-alignment như aarch64 vẫn an toàn).

## 1. Phân vai & tương thích

| Định dạng | Magic (4B) | `type_id` | Manifest | Entrypoint | Vai trò |
|---|---|---|---|---|---|
| `.qeapp` | `VQFA` | `1` (`APP`) | **bắt buộc** | **bắt buộc** | App hoàn chỉnh: code + asset + quyền |
| `.vqea` | `VQFA` | `2` (`AST`) | bắt buộc | không (trừ asset executable) | Kho tài nguyên/dữ liệu |
| `.vqe`  | `VQFA` | `3` (`MOD`) | bắt buộc (có thể tối giản) | bắt buộc | Module/bytecode/patch/plugin |

Magic dùng chung `VQFA`; `type_id` quyết định cách diễn giải. Loader phải kiểm
tra `type_id` khớp phần mở rộng khi có tên tệp, không khớp → `E_TYPE`.

### Tương thích ngược cho `.vqe` legacy (không có trailer)

- Phát hiện: 4 byte cuối tệp không phải `VQFT` → chạy **fallback mode**.
- Trong fallback: `trust = LEGACY_UNVERIFIED` (cờ trong loader), chỉ kiểm tra
  CRC/hash của từng entry trong manifest (nếu có), không có xác thực toàn
  archive.
- Chính sách sandbox: fallback chỉ được nạp khi manifest có
  `"legacy": true` **hoặc** runtime chạy ở `sandbox = permissive`. Ở
  `sandbox = strict` (mặc định thiết bị) → từ chối `E_LEGACY_UNVERIFIED`.
- `.vqe` legacy không có manifest → chỉ chấp nhận khi bật cờ runtime
  `allow_legacy_vqe` rõ ràng, và luôn chạy sandbox giới hạn quyền tối thiểu.

## 2. Binary Header (64 byte, cố định)

| Offset | Size | Kiểu | Trường | Ý nghĩa |
|---|---|---|---|---|
| 0 | 4 | u8[4] | `magic` | `VQFA` |
| 4 | 2 | u16 | `format_major` | Phiên bản container (1) |
| 6 | 2 | u16 | `format_minor` | (0) |
| 8 | 4 | u32 | `type_id` | 1 app, 2 asset, 3 module |
| 12 | 4 | u32 | `flags` | bit0 HAS_TRAILER, bit1 SIGNED, bit2 DELTA, bit3 STREAM_VERIFIED; bit8-31: dự phòng (bỏ qua) |
| 16 | 4 | u32 | `header_size` | 64 |
| 20 | 4 | u32 | `header_crc32` | CRC32 toàn bộ 64 byte header với trường này = 0 |
| 24 | 4 | u32 | `manifest_len` | Số byte manifest |
| 28 | 4 | u32 | `manifest_encoding` | 0 JSON, 1 CBOR |
| 32 | 8 | u64 | `payload_offset` | Offset bắt đầu payload |
| 40 | 8 | u64 | `payload_size` | Kích thước payload |
| 48 | 8 | u64 | `reserved0` | 0 |
| 56 | 8 | u64 | `reserved1` | 0 |

- Manifest nằm ngay sau header (`64..64+manifest_len`).
- `payload_offset >= 64 + manifest_len`, và là bội số của:
  - **64** trên thiết bị nhúng (streaming, RAM thấp),
  - **4096** khi runtime hỗ trợ mmap/page-cache (desktop/mobile).
  Khuyến nghị ghi file với 4096, loader nhúng chỉ cần yêu cầu tối thiểu 64.
- CRC32: IEEE 802.3 (đa thức `0xEDB88320`), khởi tạo `0xFFFFFFFF`, kết thúc XOR.

## 3. Versioning

| Cấp | Trường | Quy tắc |
|---|---|---|
| Container | `format_major`/`format_minor` | Major khác → **từ chối** `E_FORMAT_MAJOR`. Minor mới hơn → chấp nhận, bỏ qua trường/flag lạ. |
| Manifest spec | `spec` (`vqeaf/1.0`) | Major khác → từ chối `E_SPEC_MAJOR`. |
| Runtime | `min_runtime` (SemVer) | `min_runtime > runtime` → từ chối `E_RUNTIME_OLD`. |
| App | `version` (SemVer) | Dùng cho update/downgrade (policy riêng). |

Loader **phải bỏ qua** trường JSON lạ và bit `flags` ≥ 8 trừ khi manifest liệt
kê tính năng đó trong `required_features`. Bit flag bắt buộc mà loader không
hiểu → `E_FEATURE_REQUIRED`.

## 4. Manifest Schema (JSON; CBOR là biến thể nhị phân)

```json
{
  "spec": "vqeaf/1.0",
  "kind": "app",
  "id": "org.vqeaf.demo",
  "name": "Demo",
  "version": "1.0.0",
  "min_runtime": "0.3.0",
  "legacy": false,
  "required_features": [],
  "target": {
    "cpu": { "arch": "aarch64", "endian": "le", "pointer_bits": 64, "simd": ["neon"] },
    "gpu": { "backends": ["vulkan"], "pixel_formats": ["rgb565", "xrgb8888"],
             "max_texture_dim": 8192, "min_vram_kb": 0 },
    "memory": { "min_ram_kb": 65536, "stream_verify": true },
    "io": { "filesystem": true, "network": false }
  },
  "entry": "native/arm64/app.qen",
  "variants": [
    { "id": "native-gpu", "kind": "native", "arch": "aarch64",
      "gpu": ["vulkan"], "simd": ["neon"], "priority": 100,
      "path": "native/arm64/app_gpu.qen" },
    { "id": "native-generic", "kind": "native", "arch": "aarch64",
      "priority": 50, "path": "native/arm64/app.qen" },
    { "id": "bytecode", "kind": "vqe", "priority": 10, "path": "module/app.vqe" }
  ],
  "compression": "none",
  "dependencies": [],
  "permissions": ["ui.display", "gpu.use"],
  "profiles": ["arm64", "hdpi"],
  "entries": [
    { "path": "native/arm64/app.qen", "offset": 8192, "size": 12345,
      "profile": "arm64", "sha256": "…" }
  ],
  "signature": { "scheme": "ed25519", "path": "signature/ed25519.sig" }
}
```

Bắt buộc: `spec, kind, id, name, version, min_runtime, target, entry, entries`.
Tùy chọn: `compression, dependencies, permissions, variants, profiles,
signature, legacy`.

- `id` reverse-domain chữ thường; `entries[].offset` tính từ đầu tệp, không
  chồng lấn, không trùng `path`, không có `..`/đường dẫn tuyệt đối.
- `compression`: `none` (mặc định), `deflate` (payload nén sau giải nén được
  kiểm hash theo entry).

## 5. Trailer, checksum & toàn vẹn

Trailer 64 byte ở **cuối tệp** (chỉ khi `flags.HAS_TRAILER`):

| Offset | Size | Trường | Ý nghĩa |
|---|---|---|---|
| 0 | 4 | `trailer_magic` | `VQFT` |
| 4 | 4 | `trailer_version` | 1 |
| 8 | 4 | `payload_crc32` | CRC32 của toàn payload byte |
| 12 | 4 | `reserved` | 0 |
| 16 | 32 | `archive_sha256` | SHA-256 của header(CRC=0) + manifest + payload |
| 48 | 4 | `trailer_crc32` | CRC32 64 byte trailer với trường này = 0 |
| 52 | 4 | `flags` | dự phòng |
| 56 | 8 | `reserved` | 0 |

`archive_sha256` phục vụ xác thực theo stream (hash từng chunk, không cần
nạp cả tệp). `payload_crc32` cho kiểm tra nhanh trước khi hash đầy đủ.

### Loader flow

1. `stat` tối thiểu 64 B; đọc header; kiểm `magic`, `header_size`, `header_crc32`.
2. Kiểm `format_major`, `type_id`.
3. Đọc manifest (giới hạn `manifest_len <= 1 MiB`); parse JSON/CBOR.
4. `min_runtime` vs runtime; chọn variant theo §7.
5. Kiểm `payload_offset + payload_size <= file_size` (và `<= trailer_off`).
6. Nếu có trailer: đọc 64 B cuối, kiểm `trailer_crc32`, `payload_crc32`
   (stream), `archive_sha256` (stream).
7. Nếu không trailer: fallback §1, đánh dấu `LEGACY_UNVERIFIED`.
8. Kiểm từng entry (`offset+size` trong payload, `sha256`, không trùng path).
9. Nếu có `signature`: xác thực Ed25519 trên `archive_sha256`.
10. Nếu có delta: áp patch vào temp buffer, xác thực lại hash kết quả.
11. Mount/exec theo sandbox và `permissions`.

## 6. Bảo mật & mở rộng

- **Chữ ký Ed25519**: lưu tại entry `signature/ed25519.sig` (64 B), ký trên
  `archive_sha256`. `flags.SIGNED` + manifest `signature`. Chữ ký HMAC cũ
  (`SIGNATURE`) vẫn được chấp nhận cho tương thích nhưng bị đánh dấu
  `legacy_signature`.
- **Delta patch**: `flags.DELTA`, manifest thêm
  `"base_sha256": "…"`, `"delta": {"algorithm": "zstd-patch|bsdiff"}`.
  Header/trailer của bản mới vẫn đúng định dạng; loader áp patch rồi xác thực
  `archive_sha256` của kết quả trước khi dùng. Base được xác thực trước khi áp.
- **Mở rộng tương lai**: dùng `reserved0/1`, `flags` bit ≥ 8 và
  `required_features`; không đổi header 64 B.

## 7. Tương thích Phần cứng, CPU & GPU

### 7.1 Alignment & đọc nhị phân an toàn

- Little-endian; đọc ghi bằng `memcpy`/truy cập byte (không cast struct).
- Header 64 B (8-byte aligned); manifest 8-byte aligned; payload 64 B (nhúng)
  hoặc 4096 B (mmap). Entry table trong manifest là dữ liệu JSON - không có
  bảng nhị phân trực tiếp, nên không cần padding thêm.
- Kiểm tra overflow mọi phép cộng `offset + size` bằng u64 có giới hạn
  `file_size`.

### 7.2 `target` mở rộng

| Khóa | Trường | Ý nghĩa |
|---|---|---|
| `cpu` | `arch` (`aarch64`,`x86_64`), `endian` (`le`), `pointer_bits` (32/64), `simd` (`neon`,`sse2`,…) | Chọn binary phù hợp |
| `gpu` | `backends` (`vulkan`,`gles`,`none`), `pixel_formats`, `max_texture_dim`, `min_vram_kb` | Chọn backend/asset |
| `memory` | `min_ram_kb`, `stream_verify` | Từ chối sớm nếu RAM thấp; hash theo stream |
| `io` | `filesystem`, `network` | Cần quyền tương ứng |

### 7.3 Chọn binary/asset

1. Lọc `variants` theo `kind`, `arch`, `endian`, `pointer_bits`, `simd`,
   `gpu` backend khả dụng, RAM/VRAM đủ.
2. Sắp xếp `priority` giảm dần, chọn phần tử đầu.
3. Nếu không còn native: thử `.vqe` bytecode (`kind = vqe`).
4. Nếu GPU backend thất bại: fallback software renderer (nếu manifest cho
   phép `"render" : ["gpu","cpu"]`), nếu không → lỗi.

Mã lỗi chuẩn:

| Mã | Khi nào |
|---|---|
| `SAI_ARCH` | arch/pointer_bits/endian không khớp |
| `SAI_GPU_FORMAT` | không backend/pixel format phù hợp |
| `THIEU_RAM` | RAM/VRAM < yêu cầu tối thiểu |
| `SAI_RUNTIME` | min_runtime cao hơn runtime |
| `SAI_PERM` | quyền không được cấp |

### 7.4 Asset đa profile trong `.vqea`

- Mỗi entry có `profile` (ví dụ `hdpi`, `xhdpi`, `arm64`, `gles`, `vulkan`) và
  `variant_of` (cùng tên logic). Loader chỉ cài/giải nén profile khớp target.
- `manifest.profiles` liệt kê profile có trong gói; cho phép công cụ cài đặt
  lọc theo thiết bị (`--profiles hdpi,gles`) để giảm dung lượng.
- Asset lớn nên có `"stream": true` + `offset/size` để đọc dần qua `read_file_part`
  thay vì nạp toàn bộ vào RAM.

## 8. Edge case parse

- Tệp < 64 B, header ngắn, `header_crc32` sai → `E_HEADER`.
- `manifest_len = 0` hoặc vượt quá payload → `E_MANIFEST`.
- `payload_offset` không aligned tối thiểu, chồng manifest → `E_LAYOUT`.
- Entry chồng lấn, ngoài payload, trùng path, path traversal → `E_ENTRY`.
- Trailer không ở đúng cuối (`payload_offset+payload_size != trailer_off`) →
  `E_TRAILER` (trừ khi có padding khai báo).
- CRC/hash sai → `E_INTEGRITY`.
- `type_id` lạ, `format_major` lạ, feature bắt buộc không hỗ trợ → `E_UNSUPPORTED`.
- Manifest quá lớn / JSON lồng quá sâu → `E_MANIFEST` (giới hạn depth 32).
