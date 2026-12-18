# Thư viện đèn pin / đèn flash (`org.novalinux.flashlight`)

Thư viện dùng chung cho **Đèn pin** ở Control Center, lối tắt màn hình khóa,
`nova-hw torch` và camera flash. Nguồn chuẩn nằm ở
`tools/ui-kit/nova-flashlight.h` + `nova-flashlight.c`, đóng gói thành
`novalinux-flashlight-0.1.0.vqe` và nằm trong bundle `org.novalinux.osui`.

## 1. Nguồn gốc: port `drv-power/src/flashlight.rs`

Driver bare-metal trong
`D:\os-system\REDMI-NOTE-7-PRO\drives\crates\drv-power\src\flashlight.rs`
điều khiển PM6150L (`qpnp-flash-led-v2`) qua SPMI slave 5, peripheral `0xd300`.
Trên NovaLinux, kernel SM6150 đã có `leds-qpnp-flash-v2` sở hữu khối PM6150L
và xuất ra LED class `/sys/class/leds/led:torch_0|1`, `led:flash_0|1`,
`led:switch_0|1`; vì vậy thư viện giữ **nguyên ngữ nghĩa** của driver Rust
nhưng ghi qua các node LED class thay vì tự bit-bang SPMI:

| Thành phần `flashlight.rs` | Tương ứng trong `nova-flashlight` |
|---|---|
| `Channel::Flash0/1/2/Torch` offset `0x40/0x50/0x60/0x70` | `NV_FLASH_CHANNEL_*`, `nv_flash_channel_offset()` |
| `MAX_LEVEL = 7`, `level = (brightness*7+254)/255` | `NV_FLASH_MAX_LEVEL`, `nv_flash_level()` |
| `THERMAL_DERATE_MA = [1000, 500, 200]`, ngưỡng `<=59 → 1000`, `60..79 → 500`, `>=80 → 200` | `nv_flash_thermal_derate_ma`, `nv_flash_thermal_limit_for()`, đọc `pm6150l-tz` (fallback `pm6150-tz`) |
| `MODULE_EN 0x46 bit7`, `CHANNEL_CTRL/ENABLE offset+0x00/+0x01`, `FAULT_STATUS 0x10` short/open/droop | Hằng số trong header; fault được chốt qua `NV_FLASH_FAULT_OPEN/DROOP` |
| Khung lệnh SPMI (`spmi.rs`: opcode/priority/slave, odd parity, encode write/read) | `nv_flash_spmi_odd_parity/command/encode_write/encode_read/decode_read()` |
| `off()` tắt mọi enable rồi module; `set()` bật module + channel; flash/torch loại trừ lẫn nhau | `nv_flash_torch_set/flash_set/off()`, bật/tắt `led:switch_0|1` |

### Điểm quan trọng: node `led:switch_0|1`

Kernel `leds-qpnp-flash-v2` chỉ **nạp dòng** khi ghi `led:torch_N/brightness`
(`qpnp_flash_led_node_set`, đặt `led_on=true`) và **chưa bật phần cứng**.
Muốn LED sáng thật phải ghi `led:switch_0/brightness = 1` và
`led:switch_1/brightness = 1` (`qpnp_flash_led_switch_set`, mask 1/2). Code
shell cũ chỉ ghi `torch_0/1` nên UI báo bật nhưng đèn không sáng; thư viện
mới luôn bật switch sau khi nạp brightness và tắt switch trước khi tắt/hạ
dòng. Trên máy thật, khi bật switch điện áp pin tụt ~34 mV, tắt switch thì
hồi lại — bằng chứng LED đã tiêu thụ dòng thực.

## 2. API chính (`nova-flashlight.h`)

```c
#include "nova-flashlight.h"

nv_flash_init();                 // probe LED class + thermal zone (idempotent)
nv_flash_available();            // 1 nếu có torch/flash/white LED
nv_flash_torch_set(1, 128);      // bật đèn pin, brightness 0..255 (-1 giữ mức cũ)
nv_flash_torch_on();             // bật full (255 -> level 7 -> 900 mA trên violet)
nv_flash_torch_off();            // tắt switch rồi xóa brightness
nv_flash_flash_set(1, 255);      // camera flash (Flash0, tối đa 1500 mA, loại trừ torch)
nv_flash_off();                  // tắt mọi kênh + switch
nv_flash_is_on();                // đọc trạng thái switch/torch thực từ sysfs
nv_flash_poll();                 // đọc lại nhiệt độ; tự áp lại dòng khi nhiệt đổi
nv_flash_current_ma();           // dòng mỗi LED đang áp (mA)
nv_flash_thermal_limit();        // trần dòng hiện tại 1000/500/200 mA
nv_flash_temperature_c();        // nhiệt độ PM6150L vừa đọc (°C)
nv_flash_faults()/nv_flash_take_faults(); // bit OPEN/SHORT/DROOP đã chốt
```

Cách tính dòng: `brightness` (0..255) → level 3-bit (`(b*7+254)/255`) → dòng
`(max_ma*level+3)/7`, chặn trên bởi `min(max_ma, thermal_limit)`; tối thiểu
13 mA khi bật. `led:torch_0|1` có `max_brightness=900`, `led:flash_0|1` là
1500, fallback `white` là 255.

- **Loại trừ lẫn nhau:** bật torch sẽ xóa `flash_0/1`; bật flash sẽ xóa
  `torch_0/1`. Tắt qua lại không làm kênh kia sáng nhầm.
- **Thermal derating:** `nv_flash_poll()` đọc `pm6150l-tz/temp`; nếu nhiệt
  vượt 60 °C hạ trần xuống 500 mA, vượt 80 °C còn 200 mA, nguội trở lại thì
  phục hồi mức người dùng yêu cầu. Lỗi ghi/đọc lại hoặc switch thất bại chốt
  fault và tự tắt an toàn; `nv_flash_take_faults()` trả bit fault rồi xóa.
- **Fallback:** nếu không có node PM6150L nhưng có `/sys/class/leds/white`,
  thư viện dùng LED trắng chung (scale 0..255) để đèn pin vẫn hoạt động.
- **Override cho test/preview:** `nv_flash_paths_set(led_root, thermal_root)`
  hoặc biến môi trường `NOVA_FLASH_SYSFS`, `NOVA_FLASH_THERMAL`.

## 3. Tích hợp

- **Shell — Control Center và màn hình khóa:** cả hai cùng gọi
  `shell_torch(on)` / `torch_on()` trong `tools/shell/shell_core.c`. Hàm này
  gọi `nv_flash_torch_on/off()`, cập nhật `st_torch` và ghi bền
  `/opt/state/torch`. `shell_init_state()` gọi `nv_flash_init()` và đọc trạng
  thái switch thực (`nv_flash_is_on()`) để icon khớp phần cứng; vòng lặp
  `nova-shell-vq.c` gọi `shell_torch_poll()` (throttle 2 s) để đồng bộ nếu
  switch bị tác nhân ngoài đổi và áp thermal derating khi đèn đang bật.
  Control Center tile "Đèn pin" (`screens_system.c`) và chip đèn pin màn hình
  khóa (`screens_home.c`) vì vậy luôn đồng bộ trạng thái với nhau.
- **`nova-hw torch on|off|<0..900>`:** `tools/hw/nova-hw.c` gọi thẳng thư viện
  (mA CLI được quy đổi sang brightness 0..255), nên CLI và giao diện dùng
  cùng một đường điều khiển và cùng node switch.
- **Camera flash:** `nv_flash_flash_set()` sẵn sàng cho app camera dùng kênh
  Flash0; hiện UI mới dùng torch, flash strobe có thể gọi từ app/CLI.
- **VQE:** `tools/vqe-os/vqe_os.py` đóng gói `org.novalinux.flashlight`; shell,
  `qeaf-run`, Rust `libvui.a` và rootfs link `libnova-flashlight.a` cùng bundle.

## 4. Kiểm thử

- Host unit test (`tools/ui-kit/test_flashlight.c`) dựng sysfs giả + thermal
  zone giả: kiểm tra offset kênh, ánh xạ 3-bit, ngưỡng nhiệt, đóng khung SPMI,
  `torch_on` bật `switch_0/1`, nửa sáng 514 mA, derate 65 °C→500 mA và
  85 °C→200 mA rồi phục hồi khi nguội, tắt sạch switch, flash loại trừ torch,
  fallback `white`, thiếu node báo OPEN fault. Kết quả:
  **`FLASHLIGHT_TEST_PASS`**; bản static aarch64 chạy trên máy thật cũng đạt.
- Trên thiết bị thật (SM6150 violet): đã xác nhận `led:switch_0/1 = 1` khi
  bật và điện áp pin tụt ~34 mV; tắt trả switch/brightness về 0 và điện áp hồi.
- Khi test bằng tay nhớ tắt đèn (`nova-hw torch off` hoặc viết 0 vào
  `led:switch_0/1` + `led:torch_0/1/brightness`) và khôi phục
  `/opt/state/torch` để không để đèn sáng/ngốn pin.

## 5. Ghi chú vận hành

- Không ghi trực tiếp thanh ghi SPMI từ userspace khi kernel đã bind
  `leds-qpnp-flash-v2`: hai bên sẽ tranh chấp bus; LED class là đường đi chuẩn.
  Các hằng số/khung SPMI trong thư viện phục vụ tài liệu, kiểm thử và tương
  thích driver bare-metal.
- Nhiệt độ được lấy từ `pm6150l-tz` (die PM6150L); nếu zone này không có,
  fallback `pm6150-tz` rồi zone đầu tiên. Khi không đọc được nhiệt độ, mặc
  định 25 °C (trần 1000 mA) và không làm hỏng đường bật đèn.
- Tắt màn hình không tắt đèn pin: vòng lặp shell vẫn gọi `shell_torch_poll()`
  để tiếp tục giám sát nhiệt; người dùng tắt bằng Control Center, lối tắt màn
  hình khóa hoặc `nova-hw torch off`.
