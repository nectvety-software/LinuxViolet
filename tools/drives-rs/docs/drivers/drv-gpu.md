# drv-gpu

> GPU Adreno 612 (A6xx): CP command ring, GMU HFI, bring-up.

**Crate**: `crates/drv-gpu` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`, `drv-fw`
**Trạng thái**: khung driver đầy đủ; GMU bring-up thật cần thêm

## Mục đích

Điều khiển Adreno 612: dựng command stream PM4 type-7 cho CP, quản lý hàng đợi
HFI chia sẻ với GMU/RGMU, thứ tự bring-up (zap -> RGMU -> HFI -> power level).

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| GPU (kgsl-3d0) | `0x5000000`, 900 KiB |
| QFPROM | `0x780000` |
| GPUCC | `0x5090000` |
| IRQ | GIC SPI 300 |
| chip id | `0x06010200` (Adreno 612) |
| Power levels | 845, 745, 700, 550, 435, 290 MHz |
| Firmware | `a612_zap.mdt`, `a612_rgmu.bin`, `a630_sqe.fw` |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Gpu`, `GmuState`, `CpStream`, `pkt7_header`, `cp::*`, `HfiQueueHeader`, `HfiMessage`, `POWER_LEVELS_MHZ` |

## API chính

- `gpu.load_zap() -> load_rgmu() -> start_hfi() -> set_level(n)`.
- `CpStream::pkt7/wait_for_idle/mem_write/indirect_buffer`.
- `HfiQueueHeader::push/pop/entries_used`; `HfiMessage::encode/decode`.

## Kiểm thử

```
cargo test -p drv-gpu
```

Test header PM4, ring wrap, HFI queue full/empty và message encoding, thứ tự bring-up, chọn power level.

## Nguồn & giới hạn

- Chưa nạp firmware thật vào GMU (cần địa chỉ SMMU và HFI shared memory từ vendor headers).
- Offset thanh ghi GMU tập trung trong map, chưa có trong workspace.
