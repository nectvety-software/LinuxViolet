# drv-fingerprint

> Dấu vân tay Goodix/FPC qua SPI + TrustZone.

**Crate**: `crates/drv-fingerprint` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: khung HAL/TEE đầy đủ; protocol sensor cần hardware

## Mục đích

Tách đúng vai trò thật của máy: AP chỉ chuyển khung SPI và giữ state machine UI;
so khớp/lưu template do trusted application trong TrustZone làm.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| IRQ | TLMM GPIO 93 (active-low, pull-down) |
| Reset | TLMM GPIO 101 |
| Bus | SPI (QUP SE chọn lúc runtime) |
| Sensor | Goodix hoặc FPC |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `SensorHal`, `Trustlet`, `FpState`, `FpRequest`, `FpResult`, `SensorVendor`, `SPI_CONFIG`, `cmd` |

## API chính

- `hal.power_on()`, `hal.irq_pending()`.
- `hal.request(FpRequest::Enroll/Verify/Cancel/Delete)`.
- `hal.enroll_step()`, `hal.verify()`.

## Kiểm thử

```
cargo test -p drv-fingerprint
```

Test chuỗi power-on (reset + SPI speed + TEE init), đếm mẫu enrol, verify matched/rejected, lỗi TEE, cancel/delete.

## Nguồn & giới hạn

- Lệnh TEE và giao thức SPI sensor là reconstructed.
- Chưa có matching thật (thuộc TEE).
