# drv-touch

> Cảm ứng Novatek NT36672A TDDI trên QUP i2c1.

**Crate**: `crates/drv-touch` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: hoàn chỉnh logic; layout report có thể cấu hình

## Mục đích

Driver cảm ứng của violet: địa chỉ `0x01` cho dữ liệu, `0x62` cho lệnh
phần cứng (`0x69` reset bootloader, `0xA5` idle), reset qua GPIO 88, ngắt GPIO 89,
đọc/giải mã report và cập nhật firmware theo trang.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| Bus | QUP SE1 `i2c1 @ 0x884000`, 400 kHz |
| Địa chỉ FW / HW | `0x01` / `0x62` |
| IRQ | GPIO 89, active-low, pull-up |
| Reset | GPIO 88 |
| Chip | Novatek NT36672A (TDDI, dùng chung với panel) |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Nt36672a`, `State`, `TouchPoint`, `TouchReport`, `ReportLayout`, `decode_report`, `scale_coord`, `proto` |

## API chính

- `ts.reset()`, `ts.chip_id() -> u16`, `ts.bootloader_ready()`, `ts.start_firmware()`.
- `ts.read_report() -> TouchReport`, `ts.read_scaled(&mut [TouchPoint])`.
- `ts.update_firmware(&image)` (page protocol `0xFF`/`0x00`/`0xEE`).
- `ts.irq_pending()`.

## Kiểm thử

```
cargo test -p drv-touch
```

Test giải mã report (nhiều điểm, dừng ở status 0), buffer ngắn, scale toạ độ về 1080x2340, chuỗi reset, handshake bootloader, cập nhật firmware theo trang.

## Nguồn & giới hạn

- `ReportLayout` mặc định theo driver mainline; vendor header `nvt_touch_f7b/nt36xxx.h` không có trong workspace nên layout là cấu hình được.
- Chưa có calibrate/gesture wake.
