# drv-camera

> Camera: CCI, CSI PHY, sensor, pipeline.

**Crate**: `crates/drv-camera` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`, `drv-fw`
**Trạng thái**: khung đầy đủ; chuỗi sensor chưa có

## Mục đích

Điều khiển camera của violet: CCI I2C master, cấu hình CSI PHY theo lane rate,
probe sensor và quản lý pipeline stream.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| CCI | `0xac4a000` |
| CSI PHY 0/1/2 | `0xac65000`, `0xac66000`, `0xac67000` |
| VFE0 / VFE1 / VFE-lite | `0xacaf000`, `0xacb6000`, `0xacc4000` |
| Camera chính | Sony IMX586 (48 MP), CCI master 0 |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `CciCommand`, `CciOp`, `cci_clock_divider`, `CsiphyConfig`, `SensorConfig`, `IMX586`, `FRONT_SENSOR`, `CciI2c`, `probe_sensor`, `Camera`, `CameraState` |

## API chính

- `cci_clock_divider(19_200_000, 400_000) -> 24`.
- `csiphy.settle_count()`, `total_mbps()`, `validate()`.
- `camera.probe(&mut cci, IMX586, id_reg, id)` -> `start_stream()`.

## Kiểm thử

```
cargo test -p drv-camera
```

Test CCI word encode/decode, chia clock, settle count CSI, lane validation, probe đúng/sai id, lifecycle stream.

## Nguồn & giới hạn

- Chưa có bảng thanh ghi sensor/ISP thật (không có trong workspace).
- Encoding queue CCI là reconstructed.
