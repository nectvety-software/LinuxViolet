# drv-ir

> Hồng ngoại: NEC, RC5, Samsung và carrier 38 kHz.

**Crate**: `crates/drv-ir` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: protocol hoàn chỉnh

## Mục đích

Phát tín hiệu điều khiển từ xa qua LED IR với carrier 38 kHz (LPG PWM của PM6150L),
mã hoá các giao thức điều khiển thông dụng và giải mã NEC để kiểm tra.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| Carrier | 38 kHz, duty 1/3, LPG PM6150L `0xb100`, clock 19.2 MHz |
| LED | IR LED trên cạnh trên máy |

Timing NEC: leader 9000/4500 us, bit 560/560 (0) 560/1690 (1), trailing 560.
RC5: nửa bit 889 us, Manchester.

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Protocol`, `IrPattern`, `nec`, `encode_nec`, `encode_nec_repeat`, `decode_nec`, `encode_rc5`, `encode_samsung`, `CarrierConfig`, `Pwm`, `IrBlaster` |

## API chính

- `ir.transmit(Protocol::Nec, addr, cmd)`.
- `encode_nec(a, c)` rồi `send(&pattern)`.
- `decode_nec(&pattern) -> Option<(u8, u8)>`.

## Kiểm thử

```
cargo test -p drv-ir
```

Test layout frame NEC, roundtrip encode/decode cho 4 cặp, frame repeat, RC5 length + validate, Samsung, carrier math (period 26315 ns, prediv 505).

## Nguồn & giới hạn

- RC5 dùng đúng khung nhưng chưa mã hoá khác nhau giữa bit 1/0 ở mức mark/space (carrier bật/tắt do timer ngoài đảm nhiệm).
- RC6 chưa có (chỉ NEC/RC5/Samsung).
