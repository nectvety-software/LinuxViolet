# drv-cpufreq

> Tần số CPU Kryo 460 qua OSM.

**Crate**: `crates/drv-cpufreq` &nbsp;|&nbsp; **Phụ thuộc**: `drv-core`, `drv-soc`
**Trạng thái**: logic policy hoàn chỉnh; register OSM cần xác minh

## Mục đích

Quản lý hai cluster CPU (6 lõi silver + 2 lõi gold) trên SM6150: bảng OPP,
cửa sổ min/max, chọn OPP thấp hơn hoặc bằng yêu cầu, boost và throttle theo nhiệt độ.

## Phần cứng trên violet

| Mục | Giá trị |
|---|---|
| OSM cluster 0 (little) | `0x18321000`, 0x1400 |
| OSM cluster 1 (big) | `0x18323000` |
| OSM aux / limits | `0x18325800` |
| LMH | `0x18358800` |
| Little OPP | 1708.8 / 1593.6 / 1363.2 MHz |
| Big OPP | 2014.4 / 1708.8 / 1363.2 / 1209.6 / 1017.6 / 768.8 / 652.8 MHz |

## Mã nguồn

| File | Nội dung |
|---|---|
| `src/lib.rs` | `Osm`, `CpuFreqPolicy`, `regs::*` |

## API chính

- `CpuFreqPolicy::new(Cluster::Big)`; `set_limits(min, max)`; `request(khz)`; `boost(khz)`; `thermal_limit(temp_c)`.

## Kiểm thử

```
cargo test -p drv-cpufreq
```

Test OPP từ DTB, địa chỉ domain, làm tròn xuống OPP hợp lệ, clamp theo limit, boost không giảm xung, bậc thang nhiệt.

## Nguồn & giới hạn

- Chưa ghi thanh ghi OSM thật (cần sequence DCVS/CPR).
- Bảng OPP đã đúng từ DTB.
