# drv-telephony

> Modem, cuộc gọi, SMS và dữ liệu di động.

**Crate**: `crates/drv-telephony` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`, `drv-fw`
**Trạng thái**: SMS codec hoàn chỉnh; modem/call ở mức state machine

## Mục đích

Lớp điện thoại của violet: bring-up modem MSS, QMI voice/data, và codec SMS PDU
đầy đủ (GSM 7-bit, UCS2, địa chỉ BCD, timestamp).

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| MSS PIL | `0x4080000` |
| Modem memory | `0x8b000000` + 126 MiB |
| GLINK/SMP2P | IRQ SPI 449 / 451 |
| Dịch vụ QMI | UIM 0x0b, VOICE 0x09, WDS 0x01, WMS 0x05, DMS 0x02 |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `ModemBringup`, `ModemStep`, `GSM7_BASIC`, `pack_7bit`, `unpack_7bit`, `gsm7_decode`, `PhoneNumber`, `Timestamp`, `Encoding`, `IncomingSms`, `decode_deliver`, `encode_submit`, `Call`, `CallState`, `CallEvent`, `voice_request` |

## API chính

- `decode_deliver(&pdu) -> IncomingSms` (hỗ trợ concatenated UDH 8/16-bit).
- `encode_submit(&dest, text, ref, &mut out)` (tự chọn GSM7 hay UCS2).
- `call.handle(CallEvent::...)`.

## Kiểm thử

```
cargo test -p drv-telephony
```

Test vector chuẩn: 'hello' -> `e8 32 9b fd 06`, roundtrip pack/unpack, PDU DELIVER thật, UCS2 concat, submit GSM7/UCS2, state machine call.

## Nguồn & giới hạn

- Chưa gửi QMI thật tới modem; cần firmware + TrustZone auth.
- Chưa hỗ trợ SMS cell broadcast / WAP push.
