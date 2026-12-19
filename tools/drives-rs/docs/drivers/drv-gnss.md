# drv-gnss

> GPS: NMEA 0183 và location service.

**Crate**: `crates/drv-gnss` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: hoàn chỉnh parser; transport QMI mới ở mức khung

## Mục đích

Nhận vị trí từ GNSS engine qua NMEA, ghép thành fix (vĩ độ, kinh độ, độ cao, tốc độ,
hướng, số vệ tinh, HDOP, thời gian UTC) và quản lý trạng thái location.

## Phần cứng trên violet

GNSS nằm sau modem/ADSP; AP thấy NMEA qua QMI LOC (service `0x10`).

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `validate`, `checksum`, `Nmea`, `coord_e7`, `FixQuality`, `Fix`, `parse_utc`, `Gnss`, `GnssState`, `qmi_loc` |

## API chính

- `Nmea::parse(line)`, `n.field_str(i)`.
- `fix.apply_gga(&n)`, `fix.apply_rmc(&n)`, `fix.has_fix()`.
- `gnss.start()`, `gnss.feed_nmea(line)`, `gnss.fix()`.

## Kiểm thử

```
cargo test -p drv-gnss
```

Test checksum, field parse, đổi toạ độ ddmm.mmmm -> 1e-7 độ (48°07.038' = 481173000), UTC, GGA/RMC, câu lệnh sai, lifecycle.

## Nguồn & giới hạn

- Chỉ parser; chưa gửi/nhận QMI LOC thật.
- Hỗ trợ GGA/RMC; GSV/GSA mới bỏ qua.
- Toạ độ dùng fixed-point 1e-7.
