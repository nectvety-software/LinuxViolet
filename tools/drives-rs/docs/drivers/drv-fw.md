# drv-fw

> Định dạng firmware Qualcomm: ELF, MDT split image, board data WCN3990.

**Crate**: `crates/drv-fw` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`
**Trạng thái**: hoàn chỉnh, kiểm chứng với adsp.mdt thật

## Mục đích

Đọc và lắp ráp firmware mà boot chain violet dùng. Không nhúng lại blob
firmware: driver nhận slice từ partition gốc và dùng các parser ở đây.

## Phần cứng trên violet

Firmware trên máy:
- `/vendor/firmware_mnt/image`: `adsp.mdt` + `adsp.b00..b27`, `cdsp.mdt`, `modem.mdt`, `wlanmdsp.mbn` (ELF32 QDSP6), `bdwlan.bin`.
- `/vendor/firmware`: `a612_zap.mdt`, `a612_rgmu.bin`, `a630_sqe.fw`, `tas2563_uCDSP.bin`, `ipa_fws.mdt`, `CAMERA_ICP.elf`.

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/elf.rs` | `Elf::parse`, `Segment`, `Class::{Elf32, Elf64}`, bounds-check toàn bộ header |
| `src/mdt.rs` | `Mdt::parse`, `SegmentKind::{Header, Hash, Load, ZeroFill}`, `SegmentFileName`, `assemble()` vào window, `address_range()`, `total_mem_size()` |
| `src/bdf.rs` | `BoardData` cho `bdwlan.bin` (version word `0x04040001`) |
| `src/manifest.rs` | `VIOLET_FIRMWARE`: tên file, nguồn, bắt buộc hay không, khối phần cứng dùng |

## API chính

- `"Mdt::parse(&adsp_mdt)` rồi `mdt.segment_kind(i)`, `mdt.segment_file(i)`, `mdt.assemble(i, data, window_base, out)`.
- `manifest::find("wlanmdsp.mbn")`.

## Kiểm thử

```
cargo test -p drv-fw
```

Test dựng ELF tổng hợp và mô phỏng đúng bố cục `adsp.mdt` (header, hash, load, zero-fill); kiểm tra lỗi ảnh hỏng.

## Nguồn & giới hạn

- Quy ước `.bNN` theo đúng index program header - đã đối chiếu với `adsp.mdt` thật (29 phdr, `b00..b27`).
- Chưa xử lý ký/giải mã firmware (TrustZone lo phần xác thực).
