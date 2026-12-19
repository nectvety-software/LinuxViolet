# drv-storage

> Bộ nhớ eMMC qua SDHCI (sdhc_1).

**Crate**: `crates/drv-storage` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: driver SDHCI/eMMC hoàn chỉnh ở mức protocol

## Mục đích

Truy cập eMMC của violet: controller SDHCI `0x7c4000`, bus 8-bit non-removable,
HS200, đọc/ghi block qua PIO, ADMA2 descriptor, parse CID/CSD/EXT_CSD.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| SDHC1 | `0x7c4000` (+ ICE `0x7c8000`) |
| SDHC2 (thẻ nhớ) | `0x8804000` |
| Bus | 8-bit, non-removable, HS200 |
| LBA | 512 byte |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Sdhci`, `SdCommand`, `RespKind`, `cmd::*`, `regs::*`, `Cid`, `ExtCsd`, `csd_capacity_bytes`, `adma2` |

## API chính

- `sdhci.init()`, `set_power()`, `set_clock(khz)`, `set_bus_width(8)`, `set_high_speed()`.
- `sdhci.send_command(&SdCommand::new(idx, arg, RespKind::R1))`.
- `sdhci.read_blocks(lba, buf)`, `write_blocks(lba, buf)`.
- `ExtCsd::parse(&data).capacity_bytes()`.

## Kiểm thử

```
cargo test -p drv-storage
```

Test clock divider, power, command timeout/complete, CID (eMMC layout), CSD capacity, EXT_CSD fields, ADMA2 descriptor, 16-bit register nằm chung word 32-bit.

## Nguồn & giới hạn

- Chưa có HS200 tuning sequence và SDCC ICE.
- Dung lượng thật lấy từ EXT_CSD (`SEC_COUNT`), CSD chỉ dùng cho thẻ cũ.
