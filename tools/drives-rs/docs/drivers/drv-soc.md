# drv-soc

> Dữ liệu nền tảng SM6150 và board Redmi Note 7 Pro (violet).

**Crate**: `crates/drv-soc` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`
**Trạng thái**: dữ liệu đầy đủ từ DTB/DTS gốc

## Mục đích

Nơi duy nhất chứa các hằng số phần cứng: địa chỉ, IRQ, GPIO, rail
điện, địa chỉ peripheral PMIC, bảng OPP CPU/GPU. Driver import từ đây thay vì
hard-code.

## Phần cứng trên violet

| Module | Nội dung |
|---|---|
| `sm6150.rs` | GIC `0x17a00000`, PDC `0xb220000`, TLMM `0x03000000`, GCC `0x100000`, GPUCC `0x5090000`, DISPCC `0xaf00000`, OSM `0x18321000/0x18323000/0x18325800`, SPMI `0xc440000`, SDHCI `0x7c4000`, DWC3 USB2 `0xa800000`, QUSB2 `0x88e3000`, WCN3990 `0x18800000`, IPA `0x1e00000`, MSS `0x4080000`, IMEM `0x146aa000`, LPASS `0x62400000`, MDSS/DSI/PHY `0xae00000/0xae94000/0xae94400`, Adreno `0x5000000`, UART/I2C/BT UART `0x880000/0x884000/0xa8c000`, CCI/CSI PHY |
| `pmic.rs` | Slave id SPMI (PM6150 = 0/1, PM6150L = 4/5), địa chỉ peripheral (PON `0x800`, RTC `0x6000`, ADC `0x3100`, SMB5 `0x1000`, QG `0x4800`, vib `0x5300`, WLED `0xd800`, LCDB `0xec00`, LEDs `0xd300`, LPG `0xb100`), kênh VADC |
| `opp.rs` | OPP CPU little `[1708.8, 1593.6, 1363.2]` MHz, big `[2014.4 ... 652.8]` MHz, GPU `[845, 745, 700, 550, 435, 290]` MHz; `Cluster` |
| `violet.rs` | Thông số panel, touch, WLAN/BT, audio, dấu vân tay, `Rail` enum + tên rail, bảng rail WCN3990, vùng memory carve-out |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Platform`, `VIOLET` |
| `src/sm6150.rs` | Bản đồ SoC + `irq::*` + `spi_intid()` |
| `src/pmic.rs` | PMIC peripheral map |
| `src/opp.rs` | Bảng tần số |
| `src/violet.rs` | Wiring của board |

## API chính

- `drv_soc::VIOLET` - `Platform { soc, board, model }`.
- `drv_soc::board::{PANEL_WIDTH, TOUCH_RESET_GPIO, WCN3990_RAILS, Rail ...}`.
- `drv_soc::sm6150::spi_intid(spi)` - đổi số SPI trong DT sang INTID phần cứng.
- `drv_soc::opp::{Cluster, CPU_LITTLE_KHZ, CPU_BIG_KHZ, GPU_MHZ}`.

## Kiểm thử

```
cargo test -p drv-soc
```

Test kiểm tra tính nhất quán: bảng OPP giảm dần, rail id duy nhất, cửa sổ địa chỉ không chồng lấn, topology CPU đủ 8 nhân.

## Nguồn & giới hạn

- Crate thuần dữ liệu, không có logic điều khiển.
- Mọi giá trị đều ghi nguồn: vendor DTB, boot DTB hoặc mainline DTS.
