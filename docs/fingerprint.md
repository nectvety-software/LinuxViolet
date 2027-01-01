# Vân tay FPC1020 — kiểm tra, bring-up và lớp userspace (violet)

Trạng thái 2027-01-01: **chạm ngón tay vào cảm biến → rung** đã chạy trên máy
thật qua trustlet `fpctzapp` (nạp bằng `/dev/qseecom`, không cần
`libQSEEComAPI`/`qseecomd`). Phần capture/matching vẫn nằm trong TrustZone nên
Linux **chưa đọc được ảnh vân tay**. Tài liệu này là command pack + bảng chẩn
đoán + giao thức trustlet đã đảo ngược + các bước tiếp theo.

## 1. Command pack (chạy trên máy, `ssh root@192.168.42.1`)

```sh
# 1) Nhận diện phần cứng / driver nào đang bind
cat /proc/cmdline | tr ' ' '\n' | grep fpsensor
dmesg | grep -iE "fpc|goodix|fingerprint|qseecom"
ls -l /sys/bus/platform/devices/soc:fpc1020/driver \
      /sys/bus/platform/devices/soc:goodix_fp/driver
cat /proc/device-tree/soc/fpc1020/compatible /proc/device-tree/soc/goodix_fp/compatible
ls /dev | grep -iE "fpc|goodix|qsee|spidev|ion"

# 2) Cấu hình kernel
zcat /proc/config.gz | grep -E "FINGERPRINT|GPIO_SYSFS|SPI_GPIO|SPI_SPIDEV|DEBUG_FS"

# 3) Ngắt của cảm biến (IRQ GPIO 93) — mức hiện tại + bộ đếm
D=/sys/bus/platform/devices/soc:fpc1020
cat $D/irq
grep -i fpc /proc/interrupts

# 4) Cấp nguồn + reset cảm biến bằng tay (driver điện)
echo "vcc_spi,e" > $D/regulator_enable
echo "vdd_io,e"  > $D/regulator_enable
echo "vdd_ana,e" > $D/regulator_enable
echo reset     > $D/hw_reset

# 5) Trustlet + daemon chạm (xem §5)
ls -la /lib/firmware/image/fpctzapp.*
/usr/bin/nova-fptouch info          # chỉ nạp TA, in build/sensor info
FPTOUCH_VIB=1 /usr/bin/nova-fptouch test 60   # kích hoạt rồi theo dõi IRQ 60 s
tail -f /tmp/fptouch.log            # log của daemon chạy nền

# 6) Đọc/ghi SPI thô (chỉ để chứng minh bus không lộ ra Linux — trả toàn 00)
/tmp/fpprobe id
/tmp/fpprobe reg 0
```

## 2. Bảng chẩn đoán (kết quả thực trên máy)

| Mục | Kết quả | Bằng chứng |
|---|---|---|
| Cảm biến | **FPC1020** | cmdline `androidboot.fpsensor=fpc`; driver `fpc1020` bound, `goodix_fp` không có driver |
| Driver kernel | Đang bind, **chỉ lái điện** | `fpc1020_tee.c`: "This driver will NOT send any commands to the sensor"; `dmesg`: `IRQ after reset 93=1`, `fpc1020_probe: ok` |
| Chân GPIO | reset 101, IRQ 93 | `/proc/device-tree/soc/fpc1020`, `/proc/interrupts` → `msmgpio-dc 93 Edge soc:fpc1020` |
| Nguồn | `pm6150l_l10` (vcc_spi/vdd_io/vdd_ana) | DT `violet-sm6150-fingerprint.dtsi` |
| Bus SPI trong DT | **Không có** (TZ giữ) | `pinmux-pins` chỉ có `qup13` (UART BT), `qup12` (SPI IR); spidev duy nhất là codec |
| TEE | `/dev/qseecom`, `/dev/ion` có; QSEOS **0x14** | `QSEECOM: qseecom_probe: qsee_version = 0x1400000` |
| Trustlet | `fpctzapp` ELF32, 8 segment, 2 649 539 B | `/lib/firmware/image/fpctzapp.{mdt,b00..b07}`; `dmesg`: `App with id N (fpctzapp) now loaded` |
| Lệnh TA qua `/dev/qseecom` | init OK, sensor info OK | `sensor init (10,0): OK`, `sensor init2 (10,5): OK`, `bio init (11,0): OK`, `(6,2): OK sensor=64 product=80` |
| Chạm tay → IRQ | **Có**, chỉ sau khi kích hoạt `(10,3)` | trước kích hoạt: chạm không đổi bộ đếm; sau: mỗi lần chạm tăng, giữ tay tăng theo khung hình (~23 fps) |
| Chạm tay → rung | **Đã chạy** (user xác nhận 2027-01-01) | `/tmp/fptouch.log`: `touch #N (count=…)` đúng 1 dòng mỗi lần chạm, rung 1 nhịp 30 ms |
| Config kernel | `CONFIG_FINGERPRINT_FPC1020=y`, `CONFIG_FINGERPRINT_GF3208=y`, `CONFIG_SPI_SPIDEV=y`, `CONFIG_GPIO_SYSFS=y`, `CONFIG_DEBUG_FS=y`, `CONFIG_SPI_GPIO` **chưa** bật | `zcat /proc/config.gz` |

## 3. Patch/đã thay đổi

- `kernel/novalinux.config`: thêm `CONFIG_DEBUG_FS=y` để đọc pinctrl.
- DTB vendor (`/root/build/violet-ota/dtb.img`): **không** sửa; bản thử thêm
  `spi@888000` + `spidev@0` (`/root/build/violet-dtb-fp.dts`) làm bootloop và
  đã lùi lại bằng `dtb.orig.img`.
- Rollback nhanh khi boot lỗi: vào fastboot (Nguồn + Giảm âm lượng) rồi
  `fastboot flash boot out/boot-novalinux.img`.

## 4. Giao thức trustlet `fpctzapp` (đảo ngược từ HAL stock)

Nguồn: `fingerprint.fpc.default.so` + `libQSEEComAPI.so` trong `vendor.img`
stock (`/root/build/fpc-hal/`, mount từ
`/mnt/d/os-system/romwork/hmnote7pro/orig/vendor.img`) và
`drivers/misc/qseecom.c` của kernel LineageOS. HAL không bị strip nên giữ đủ
tên hàm (`fpc_tac_*`, `fpc_tee_*`, `fpc_irq_*`).

**Nạp app** (`fpc_tee_init` → `fpc_tac_open` → `QSEECom_start_app`):

- `open("/dev/qseecom")`, `ioctl(GET_QSEOS_VERSION = _IOWR(0x97,10,uint32_t))`.
- ION (`/dev/ion`, `ION_IOC_ALLOC = _IOWR('I',0,struct{u64 len; u32 heap_id_mask;
  flags; fd; unused;})`): shared buffer 0x80 từ heap **27** (`1<<27`), làm tròn
  4K, `mmap` RW/SHARED; `ioctl(SET_MEM_PARAM = _IOWR(0x97,8,{s32 fd; void *virt;
  u32 len;}))`.
- Image = các file nối tiếp `mdt|b00|…|b07` vào một ION buffer heap **19**
  (`1<<19`); đọc 64 byte đầu của `.mdt` để lấy ELF class (`app_arch` = 1 cho
  ELF32) và `e_phnum` (8). `ioctl(LOAD_APP = _IOWR(0x97,7,{mdt_len, img_len,
  ifd_data_fd, img_name[64], app_arch, app_id}))`. Kernel tự nạp `cmnlib` cho app
  32 bit. Đóng fd qseecom → kernel tự dỡ app.
- Payload lệnh: ION buffer 0x1490 byte (heap 27).

**Mỗi lệnh** (`fpc_tac_transfer` → `QSEECom_send_modified_cmd`):

```
payload (ION buffer)  : { u32 group; u32 command; u32 args...; }
shared buffer 64 B    : [0..3] = 0x1490 (độ dài payload)
                        [4..11] kernel ghi địa chỉ vật lý của ION buffer
ioctl(SEND_MODFD_CMD_64 = _IOWR(0x97,35,{cmd, 64, resp = sb+64, 64,
      ifd_data[4] = {{fd = payload_fd, cmd_buf_offset = 4}, {0,0}×3}}))
status = int32 ở đầu resp; âm = lỗi (container bit 20..25, loại bit 26..30);
class -14 = TA bận → thử lại sau 10 ms, rồi 20 ms → -13 (timeout)
```

Kernel dùng `fd > 0` để biết entry ION nào có hiệu lực (fd 0 = không có).

**Bảng lệnh** (`(group, command)`, lấy từ bảng hằng `.rodata` 0x1f140.. của HAL):

| Group | Lệnh | Ý nghĩa (theo hàm HAL) |
|---|---|---|
| 10 | 0, 5 | `fpc_tee_sensor_init`: init cảm biến (5 gửi sau khi có IRQ) |
| 10 | **3** | `fpc_tee_wait_finger_down`: chờ ngón tay chạm xuống → IRQ |
| 10 | **2** | `fpc_tee_wait_finger_lost`: chờ nhấc tay → IRQ |
| 10 | **1** | xác nhận/đọc trạng thái sau ngắt; **1 = không có/ngón tay đã nhấc** |
| 10 | 7, 8, 9 | khác (force sensor, debug) |
| 11 | 0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 18 | bio/identity (0 = `fpc_tee_bio_init`) |
| 12 | 1 | `fpc_tee_get_build_info` (cần buffer 0x418 riêng của HAL; qua payload chung trả lỗi `0xE8A80031`) |
| 6 | 0..4 | sensor info (`(6,2)` → payload[8], payload[9]) |
| 8, 5, 3, 4 | — | template DB, enroll/auth, hw auth |

Lệnh info chỉ hợp lệ **sau** `(10,0)`; gọi trước đó kernel trả `-22` ở
`scm_call()`.

## 5. Lớp userspace

Giai đoạn 1 (capture/matching chưa có):

- `/usr/bin/nova-fptouch` (nguồn `tools/fingerprint/fptouch.c`, build bằng
  `build/make_rootfs.sh` với zig musl static, 72 KB; `init` chạy nền sau
  `nova-btagent`, log `/tmp/fptouch.log`).
- Trình tự như `fpc_hal_open` của HAL stock: nạp TA → `(10,0)` → mở node `irq`
  → `(10,5)` → `(11,0)` → vòng lặp:
  - **DOWN:** `(10,3)` → đọc node `irq` → `poll(POLLPRI)` → IRQ → `(10,1)`; trả
    1 = cạnh giả (bỏ qua), khác 1 = chạm → rung 30 ms qua
    `/sys/class/leds/vibrator/{duration,activate}`.
  - **UP:** `(10,2)` → `poll` → `(10,1)` = 1 → quay lại DOWN.
- Tôn trọng `/opt/state/haptics` (tắt rung trong Settings thì thôi rung).
- Chế độ chẩn đoán: `nova-fptouch info`, `FPTOUCH_VIB=1 nova-fptouch test N`;
  env `FPTOUCH_MS`, `FPTOUCH_LOG`, `FPTOUCH_TA_DIR`.
- Không dùng dữ liệu này làm xác thực sinh trắc học.

**Cạm bẫy đã gặp khi viết daemon:**

- `sysfs_notify()` của node `irq` **cài cờ tới khi node được đọc**. Mọi lệnh TA
  (kể cả arm) tạo cạnh ngắt; nếu `poll()` ngay sau lệnh mà không đọc node trước
  thì daemon tự đánh dấu "touch" liên tục (đo được 1737 touch/60 s không có ngón
  tay). Phải đọc node `irq` sau **mọi** lệnh TA.
- Cảm biến báo IRQ mỗi khung hình (~23 fps) khi ngón tay còn chạm, nên không thể
  re-arm `(10,3)` ngay sau ngắt — phải đi qua pha UP với `(10,2)`+`(10,1)`.
- Đọc `/proc/interrupts` mỗi 40–80 ms (bản daemon cũ) vừa trễ vừa dễ parse sai
  (lấy số hiệu IRQ `188:` thay vì bộ đếm sau dấu `:`); `poll()` node `irq` là
  đúng cách HAL stock dùng.

Giai đoạn 2 (xác thực thật): đã có đường nạp TA; cần `(10,3)` → `capture_image`
(các lệnh group 3/5/8) → lấy ảnh từ payload → thuật toán matching ngoài TEE.

Khi có xác thực, nối vào **Settings → Face ID & mật mã** bằng cùng cổng hiện
có của Face ID (khóa màn hình, khóa ứng dụng, mã hóa tệp).

## 6. Tiêu chí nghiệm thu

- [x] `dmesg` có `fpc1020_probe: ok`, không lỗi regulator/GPIO.
- [x] Nạp được trustlet `fpctzapp` qua `/dev/qseecom` (app_id, `sensor init OK`).
- [x] Chạm ngón tay vào cảm biến: bộ đếm `grep fpc /proc/interrupts` tăng sau
      khi kích hoạt `(10,3)` (user chạm thử 2027-01-01).
- [x] Daemon `nova-fptouch` rung đúng 1 nhịp mỗi lần chạm (user xác nhận).
- [ ] Đọc được ID cảm biến qua bus SPI (không khả thi — bus nằm trong TZ).
- [ ] Capture/matching chạy và được Settings dùng để mở khóa.
