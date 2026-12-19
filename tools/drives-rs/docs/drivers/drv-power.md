# drv-power

> Khối nguồn: SPMI, sạc, pin, ADC, phím, rung, đèn pin, ngủ sâu.

**Crate**: `crates/drv-power` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: logic hoàn chỉnh; map thanh ghi PMIC cần xác minh

## Mục đích

Toàn bộ quản lý nguồn của violet dưới một crate, mỗi khối một module.

## Phần cứng trên violet

| Module | Phần cứng |
|---|---|
| `spmi` | Arbiter `0xc440000`; frame command/address/parity |
| `charger` | PM6150 SMB5: chgr `0x1000`, dcdc `0x1100`, batif `0x1200`, usb `0x1300`, dc `0x1400`, typec `0x1500`, misc `0x1600`; PD PHY `0x1700` |
| `battery` | Mô hình OCV + đếm coulomb |
| `gauge` | VADC `0x3100`, VBAT_SNS kênh `0x84`, Vref 1.875 V |
| `keys` | PON `0x800` (KPDPWR/RESIN), PM6150L GPIO2 (vol-up), IMEM `0x146aa65c` |
| `vibrator` | PM6150 SID1 `0x5300`, LDO 2.8 V |
| `flashlight` | PM6150L `0xd300`: flash_0/1/2 + torch |
| `sleep` | PDC `0xb220000`, RPMh, SPM |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/spmi.rs` | `RegisterAccess`, `odd_parity`, opcode |
| `src/charger.rs` | `Charger`, `ChargerStatus`, `UsbType`, `BatteryStatus`, `JeitaAction`, `THERMAL_MITIGATION_MA = [3000, 2500, 2300, 2000, 1500, 800, 500, 100, 50, 0]` |
| `src/battery.rs` | `BatteryModel`, `OcvTable`, `LIPO_4V4`, `FULL_MV = 4380` |
| `src/gauge.rs` | `Vadc`, đọc raw/uv/vbat với chia 3 |
| `src/keys.rs` | `Key`, `KeyDecoder` (debounce 15 ms, long-press 500 ms), `RestartReason` |
| `src/vibrator.rs` | `Vibrator`, `VibEffect` |
| `src/flashlight.rs` | `FlashLed`, `Channel`, derate 1000/500/200 mA |
| `src/sleep.rs` | `SleepManager`, `SleepConstraints`, `SleepVerdict`, `LowPowerMode`, `WakeSource`, `SleepSet`, `rpmh_cmd` |

## API chính

- `charger.status()`, `set_input_current_limit(ma)`, `apply_jeita(temp_c)`.
- `battery.update(mv, ma, dt_ms) -> soc_milli`, `resync(mv)`.
- `keydecoder.feed(Key::Power, pressed, now_ms)`.
- `vibrator.on(ms, now)`, `effect(VibEffect::Click)`.
- `sleep.decide(&constraints) -> SleepVerdict`.

## Kiểm thử

```
cargo test -p drv-power
```

Test parity SPMI, decode trạng thái sạc, JEITA, đếm coulomb chính xác (25% sau 1 giờ 1 A trên pin 4000 mAh), clamp 0/100%, debounce phím, long-press, ánh xạ rung, ovp đèn pin, policy ngủ sâu.

## Nguồn & giới hạn

- Map thanh ghi SMB5/WLED/vib/ADC là reconstructed: chỉ `regs` cần đối chiếu.
- JEITA threshold là mặc định Qualcomm thông thường, có thể chỉnh từ DTB (`qcom,jeita-*`).
