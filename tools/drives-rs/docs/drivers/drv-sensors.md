# drv-sensors

> Cảm biến qua SSC và xoay màn hình.

**Crate**: `crates/drv-sensors` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: hoàn chỉnh

## Mục đích

Đọc sự kiện cảm biến từ sensor service (ADSP/SLPI) qua QMI và quyết định
hướng màn hình từ vector trọng lực.

## Phần cứng trên violet

Sensor có trên violet (từ `sensors.ssc.so`):
accelerometer, gyroscope, magnetometer, proximity, ambient light, hall effect
(có biến thể calibrated/uncalibrated cho 3 cảm biến đầu).

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/ssc.rs` | `SensorKind`, `SensorEvent`, `Vec3`, `SscClient`, `SscTransport`, `SensorInfo`, `VIOLET_SENSORS`, `decode_event_payload` |
| `src/rotation.rs` | Port của `display_orientation.c`: deadband 250 mg, dominance 1.30 (Q8 332) |

## API chính

- `client.enable(handle, rate_hz)`, `client.disable(handle)`, `client.next_event()`.
- `policy.feed(gx, gy)`, `policy.poll() -> Option<Orientation>`.

## Kiểm thử

```
cargo test -p drv-sensors
```

Test QMI decode event vector/proximity/light/hall, lỗi payload, enable/disable; policy xoay: giữ khi nằm phẳng, chéo, ngưỡng đúng 1.30, độ trễ.

## Nguồn & giới hạn

- Layout payload theo log string của HAL vendor (ts + xyz + status).
- Sensor list là bảng mặc định; registry thật parse từ SSC registry partition.
