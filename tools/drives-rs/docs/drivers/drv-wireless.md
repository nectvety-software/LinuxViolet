# drv-wireless

> WCN3990: Wi-Fi, Bluetooth, FM.

**Crate**: `crates/drv-wireless` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`, `drv-fw`
**Trạng thái**: logic hoàn chỉnh; firmware handshake cần hardware

## Mục đích

Cấp nguồn, nạp firmware và điều khiển combo chip WCN3990: Wi-Fi (SNOC), Bluetooth
(QUP UART), FM.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| Wi-Fi | `0x18800000` (8 MiB), CE IRQ SPI 414..425, MSA `0x93300000` 2 MiB |
| BT UART | `0xa8c000`, tối đa 3.2 Mbaud |
| WLAN_EN | TLMM GPIO 98 |
| CX-MX / XO / RFA / CH0 | pm6150 LDO9, pm6150l LDO1/2/10 |
| Firmware | `wlanmdsp.mbn`, `bdwlan.bin` |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Wcn3990Power`: bật/tắt rail và enable strap, `wlfw_request` |
| `src/ce.rs` | `RingEntry`, `entries_used/free`, `next_index`, `slot`, `entry_ready` |
| `src/wifi.rs` | `WlfwHandshake`, `WlfwState`, `WlfwMsg`, `WlfwAction` |
| `src/bt.rs` | `H4`, `HciEvent`, `encode_command`, `encode_acl`, `parse_event`, `TlvSegments`, `baud_rate_params`, opcode |
| `src/fm.rs` | `FmRadio`, `FmState`, `Band`, `BAND_FM`, `opcode` |

## API chính

- `power.power_on()/power_off()`.
- `handshake.step(WlfwMsg::...)` -> `WlfwAction`.
- `FmRadio::tune(khz)`, `seek()`, `set_mute()`.

## Kiểm thử

```
cargo test -p drv-wireless
```

Test thứ tự rail và đảo ngược khi tắt, encode H4/HCI event, TLV, wrapper CE, state machine WLFW (đúng thứ tự, lỗi sticky), FM band tuning/seek.

## Nguồn & giới hạn

- Chưa nạp firmware thật vào WCN3990; cần SNOC CE ring base từ vendor headers.
- WLFW message flow mô hình theo tài liệu bring-up, chưa có message id chính xác.
