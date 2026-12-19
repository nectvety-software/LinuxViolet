# drv-display

> Màn hình: DSI host, panel NT36672A, đèn nền WLED, LCD bias.

**Crate**: `crates/drv-display` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: DSI + panel + WLED + LCDB hoàn chỉnh; DPU/MDP chưa có

## Mục đích

Chuỗi hiển thị của violet: MDSS DSI0 -> panel NT36672A 1080x2340 video mode,
đèn nền PM6150L WLED5, và LCD bias cấp AVDD/AVEE cho panel.

## Phần cứng trên violet

| Khối | Địa chỉ / chân |
|---|---|
| MDSS MDP | `0xae00000` |
| DSI0 controller | `0xae94000` |
| DSI0 PHY | `0xae94400` (+ `0xae01400`, `0xae94200`) |
| DISPCC | `0xaf00000` |
| Panel reset | TLMM GPIO 91 |
| WLED5 | PM6150L SID 5, `0xd800` |
| LCDB | PM6150L SID 5, `0xec00` |
| VDDI panel | pm6150 LDO13 (1.8 V) |
| DSI PHY vcca | pm6150 LDO4 (0.925 V) |
| DSI vdda | pm6150l LDO3 (1.232 V) |

Panel: 1080x2340@60, 4 lane, RGB888, porch H 90/2/120, V 10/3/8, lane map `<1 2 3 0>`.

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/dsi.rs` | `DsiHost`, `Timing`, `PhyTiming`, `DcsPacket`, `encode_dcs`, `DsiOps`, register map DSI 6G |
| `src/panel.rs` | `Nt36672a`, `PanelState`, `Step`, `SHENCHAO_INIT`, `SHENCHAO_DEINIT`, `default_timing()`, `run_sequence` |
| `src/wled.rs` | `Wled5`: số string = 2, current limit 25 mA, brightness 12-bit, CABC, đếm OVP và tắt boost khi bão OVP |
| `src/lcdb.rs` | `Lcdb`: bật LDO/NCP/module theo thứ tự trước khi panel lên |

## API chính

- `panel.power_on()` -> `prepare(&mut dsi)` -> `enable(&mut dsi)`; tắt theo chiều ngược lại.
- `panel.set_brightness(&mut dsi, 0..=4095)`.
- `wled.enable()`, `wled.set_brightness()`, `wled.handle_interrupt()`.
- `dsi.send_dcs(cmd, params)`, `dsi.phy_timing(&timing)`.

## Kiểm thử

```
cargo test -p drv-display
```

Test DCS encoding (short/long), số học timing (pclk 183024 kHz, bit clock, byte clock), thứ tự init sequence, lifecycle panel, bad path OVP.

## Nguồn & giới hạn

- Chưa có DPU/MDP (layer mixer, SSPP) - hiện tại chỉ DSI + panel.
- Offset thanh ghi DSI tập trung ở `regs` để đối chiếu với `mdss_dsi.h` của vendor.
- Cần panel thật để xác nhận chuỗi reset 200 ms/200 ms.
