# drv-core

> Nền tảng dùng chung: MMIO, bitfield, bus trait, QMI, spinlock, DMA.

**Crate**: `crates/drv-core` &nbsp;|&nbsp; **Phụ thuộc**: không
**Trạng thái**: hoàn chỉnh, ổn định

## Mục đích

Định nghĩa mọi thứ mà driver cần từ môi trường chạy: các trait bus
(`I2c`, `Spi`, `Uart`, `Spmi`, `Gpio`, `Clock`, `Regulator`, `Reset`,
`Firmware`, `IrqController`, `Delay`, `DmaAllocator`), truy cập thanh ghi
volatile (`Mmio`, `Reg32`, `Field`), mã hoá QMI, khoá quay và tiện ích thời
gian. Crate này không biết gì về SM6150 hay về một OS cụ thể.

## Phần cứng trên violet

Không có địa chỉ phần cứng - đây là lớp trừu tượng thuần.

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/mmio.rs` | `Mmio`: cửa sổ thanh ghi volatile, đọc/ghi 8/16/32-bit, `update32`/`set32`/`clear32`/`poll32` có timeout |
| `src/reg.rs` | `Field`: bitfield hằng số (`new`, `mask`, `get`, `get_signed`, `set`, `clear`, `fill`, `is_set`) |
| `src/bus.rs` | `Reg32` và toàn bộ trait bus thiết bị |
| `src/qmi.rs` | Header QMI 7 byte, iterator TLV, `encode_tlv`, `find_tlv`, `build_message` |
| `src/sync.rs` | `SpinLock`/`SpinGuard` dùng `AtomicBool` |
| `src/time.rs` | `wait_for` (poll có timeout), `Duration`, `FakeDelay` |
| `src/dma.rs` | `DmaRegion` (địa chỉ vật lý + view slice) và `BumpDma` |
| `src/irq.rs` | `IrqHandler`, `IrqAction`, `IrqRouter`, `IrqLine` |
| `src/error.rs` | `Error` hợp nhất cho toàn bộ stack |

## API chính

- `Mmio::read32/write32/update32(offset, Field, value)`
- `Field::new(shift, width)` - kiểm tra tại compile time.
- `qmi::MessageHeader::parse/encode/payload`, `qmi::TlvIter`, `qmi::build_message`.
- `SpinLock::lock()` trả về guard RAII.

## Kiểm thử

```
cargo test -p drv-core
```

Test chạy trên host với bộ nhớ giả (`Mmio` trên mảng `u32` thật), không cần phần cứng.

## Nguồn & giới hạn

- `Mmio::new` là `unsafe`: caller chịu trách nhiệm về vùng nhớ đã map.
- Không có allocator: mọi buffer do caller cấp.
- `Delay::now_us` mặc định trả về 0 nếu nền tảng không có counter.
