# drv-usb

> USB peripheral: DWC3 + QUSB2 PHY.

**Crate**: `crates/drv-usb` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: hoàn chỉnh ở mức protocol

## Mục đích

USB gadget của violet chỉ dùng USB2 high-speed: DWC3 tại `0xa800000`, QUSB2 PHY
`0x88e3000`; USB3 (`0xa600000`) không nối.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| USB2 DWC3 | `0xa800000` (0xcd00) |
| QUSB2 PHY | `0x88e3000` |
| USB3 DWC3 / PHY | `0xa600000` / `0x88e2000`, `0x88e6000` (không dùng) |
| EUD | `0x88e0000` |
| VDD / 1.8 V / 3.0 V | pm6150 LDO4 / LDO11 / LDO17 |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Dwc3`, `Gadget`, `GadgetState`, `UsbEvent`, `DeviceDescriptor`, `EndpointDescriptor`, `Qusb2Tune`, `regs`, `phy`, `dep_cmd` |

## API chính

- `gadget.handle(UsbEvent::Connect/Reset/SetAddress/SetConfiguration/Suspend/Resume)`.
- `dwc3.start()`, `set_address(a)`, `ep_command(cmd, param, ioc)`.
- `Qusb2Tune::VIOLET.apply(write_fn)`.

## Kiểm thử

```
cargo test -p drv-usb
```

Test state machine USB (chuẩn chương 9), event sai, descriptor 18 byte, endpoint descriptor, DCFG theo speed, tuning ghi đủ 6 thanh ghi.

## Nguồn & giới hạn

- Chưa có interrupt handler / event ring thật.
- Giá trị tuning QUSB2 cần xác nhận với vendor DT.
