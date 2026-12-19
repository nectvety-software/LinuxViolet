# drv-audio

> Âm thanh: SoundWire, WCD9375, TAS2563, LPASS, jack tai nghe.

**Crate**: `crates/drv-audio` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`, `drv-fw`
**Trạng thái**: routing + MBHC + AFE hoàn chỉnh; reg map codec cần xác minh

## Mục đích

Toàn bộ audio của violet: codec WCD9375 trên hai SoundWire master, loa TAS2563 qua
I2S, macro LPASS và nhận diện jack 3.5 mm.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| TX macro / swr2 | `0x62ec0000` / `0x62ed0000`, IRQ 137 |
| RX macro / swr1 | `0x62ee0000` / `0x62ef0000`, IRQ 138 |
| VA macro | `0x62f20000` |
| WCD9375 reset | GPIO 24 |
| TAS2563 | i2c4 `0xa80000`, addr `0x4c`, reset GPIO 22 |
| WCD937x slave RX/TX | swr1 addr 4, swr2 addr 3 |
| AFE MI2S | PRIMARY 16, SECONDARY 18, QUATERNARY 22 |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/soundwire.rs` | `FrameShape`, `SlaveId`, `enumerate`, `BankedAccess`, `PortConfig` |
| `src/wcd9375.rs` | `MixerCtl`, `PlaybackPath`, `HEADPHONES` (13 lệnh), `HANDSET` (6), `Mbhc`, `JackType`, `JackEvent`, `Wcd9375`, `CodecBus` |
| `src/lpass.rs` | `Macro`, `macro_regs`, `AfePort`, `PRIMARY_MI2S_RX`... |
| `src/tas2563.rs` | `Tas2563`, `regs`, `INIT_SEQUENCE`, `pll_divider` |

## API chính

- `codec.set_playback_path(PlaybackPath::Headphones)`.
- `codec.jack_update(Option<ohm>, now_ms) -> Option<JackEvent>`.
- `amp.power_on()`, `configure_stream(fs, bclk)`, `protection_ok()`.
- `AfePort { ... }.validate()`.

## Kiểm thử

```
cargo test -p drv-audio
```

Test path mixer nguyên văn từ XML, phân loại trở kháng jack + button, debounce, SoundWire enumeration, PLL amp, AFE port.

## Nguồn & giới hạn

- Register WCD9375/TAS2563 là map cần đối chiếu; routing control names là thật.
- MBHC threshold là mặc định fallback (codec tự calibrate lúc boot).
