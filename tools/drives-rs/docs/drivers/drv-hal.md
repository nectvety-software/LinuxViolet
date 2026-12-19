# drv-hal

> Lắp ráp toàn bộ stack: registry tính năng và thứ tự boot.

**Crate**: `crates/drv-hal` &nbsp;|&nbsp; **Phụ thuộc**: tất cả các crate trên
**Trạng thái**: hoàn chỉnh

## Mục đích

Mặt HAL duy nhất của board: đăng ký đúng một driver cho mỗi tính năng người dùng,
mô tả trạng thái và thứ tự khởi tạo phụ thuộc.

## Phần cứng trên violet

27 tính năng: screen, touch, gpu, charger, battery, usb, storage, sensors, rotation, flashlight, power-key, volume-keys, bluetooth, wifi, haptics, audio, camera, deep-sleep, gps, infrared, headset, calls, sms, mobile-data, cpu-frequency, fingerprint, fm-radio.

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Feature`, `FeatureStatus`, `Registry`, `Board`, `InitStage`, `INIT_ORDER`, `stage_of`, `violet_registry` |

## API chính

- `violet_registry() -> Registry` (đủ 27).
- `registry.describe(&mut buf)`.
- `Board::new(drv_soc::VIOLET)`.

## Kiểm thử

```
cargo test -p drv-hal
```

Test mọi feature có driver, tên/id duy nhất, đăng ký trùng bị từ chối, describe đủ 27 dòng, thứ tự boot hợp lệ.

## Nguồn & giới hạn

- Registry tĩnh (không alloc) nên việc khởi tạo driver thật do kernel gọi theo `INIT_ORDER`.
- Chưa gắn bus thật (SPI/I2C/SPMI/MMIO) vào crate này.
