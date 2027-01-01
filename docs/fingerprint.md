# Vân tay FPC1020 — kiểm tra, bring-up và lớp userspace (violet)

Trạng thái 2026-12-31: driver platform `fpc1020` probe OK; phần capture/matching
nằm trong TrustZone nên Linux hiện **chưa đọc được vân tay**. Tài liệu này là
command pack + bảng chẩn đoán + các bước tiếp theo.

## 1. Command pack (chạy trên máy, `ssh root@192.168.42.1`)

```sh
# 1) Nhận diện phần cứng / driver nào đang bind
cat /proc/cmdline | tr ' ' '\n' | grep fpsensor
dmesg | grep -iE "fpc|goodix|fingerprint|qseecom"
ls -l /sys/bus/platform/devices/soc:fpc1020/driver \
      /sys/bus/platform/devices/soc:goodix_fp/driver
cat /proc/device-tree/soc/fpc1020/compatible /proc/device-tree/soc/goodix_fp/compatible
ls /dev | grep -iE "fpc|goodix|qsee|spidev"

# 2) Cấu hình kernel
zcat /proc/config.gz | grep -E "FINGERPRINT|GPIO_SYSFS|SPI_GPIO|SPI_SPIDEV|DEBUG_FS"

# 3) Ngắt của cảm biến (IRQ GPIO 93)
grep -i fpc /proc/interrupts
cat /sys/bus/platform/devices/soc:fpc1020/irq       # mức hiện tại của chân IRQ: 1

# 4) Cấp nguồn + reset cảm biến bằng tay (driver điện)
D=/sys/bus/platform/devices/soc:fpc1020
echo "vcc_spi,e" > $D/regulator_enable
echo "vdd_io,e"  > $D/regulator_enable
echo "vdd_ana,e" > $D/regulator_enable
echo reset     > $D/hw_reset

# 5) Đọc/ghi SPI thô (khi đã có bus)
/tmp/fpprobe id
/tmp/fpprobe reg 0
/tmp/fpprobe raw a0 00 00 00

# 6) Đếm ngắt khi chạm vân tay
/tmp/fpirq.sh          # in count mỗi giây khi có ngắt mới
```

## 2. Bảng chẩn đoán (kết quả thực trên máy)

| Mục | Kết quả | Bằng chứng |
|---|---|---|
| Cảm biến | **FPC1020** | cmdline `androidboot.fpsensor=fpc`; driver `fpc1020` bound, `goodix_fp` không có driver |
| Driver kernel | Đang bind | `/sys/bus/platform/devices/soc:fpc1020/driver -> .../bus/platform/drivers/fpc1020` |
| Probe | OK | `dmesg`: `IRQ after reset 93=1`, `fpc1020_probe: ok`, `fpc1020_init OK` |
| Chân GPIO | reset 101, IRQ 93 | `/proc/device-tree/soc/fpc1020`, `/proc/interrupts` → `msmgpio-dc 93 Edge soc:fpc1020` |
| Ngắt | Có, mới 2 lần (từ probe) | `grep fpc /proc/interrupts` |
| Nguồn | `pm6150l_l10` (vcc_spi/vdd_io/vdd_ana) | DT `violet-sm6150-fingerprint.dtsi` |
| Bus SPI trong DT | **Không có** | `pinmux-pins` qua debugfs: không có chân QUP nào cho cảm biến; chỉ `qup13` (UART BT) và `qup12` (SPI IR) |
| spidev | Chỉ `/dev/spidev0.1` (codec `qcom,spi-msm-codec-slave`) | bơm SPI vào trả toàn `00` |
| TEE | `/dev/qseecom` tồn tại | dmesg: `QSEECOM: qseecom_probe: qsee_version = 0x1400000` |
| Config kernel | `CONFIG_FINGERPRINT_FPC1020=y`, `CONFIG_FINGERPRINT_GF3208=y`, `CONFIG_INPUT_FINGERPRINT=y`, `CONFIG_SPI_SPIDEV=y`, `CONFIG_GPIO_SYSFS=y`, `CONFIG_DEBUG_FS=y` (vừa bật), `CONFIG_SPI_GPIO` **chưa** bật, `CONFIG_FINGERPRINT_FPC_TEE`/`GOODIX_TA` tắt | `zcat /proc/config.gz` |

## 3. Patch/đã thay đổi

- `kernel/novalinux.config`: thêm `CONFIG_DEBUG_FS=y` để đọc pinctrl.
- DTB vendor (`/root/build/violet-ota/dtb.img`): **không** sửa; bản thử thêm
  `spi@888000` + `spidev@0` (`/root/build/violet-dtb-fp.dts`) làm bootloop và
  đã lùi lại bằng `dtb.orig.img`.
- Rollback nhanh khi boot lỗi: vào fastboot (Nguồn + Giảm âm lượng) rồi
  `fastboot flash boot out/boot-novalinux.img` (ảnh tốt đang chạy: sha
  `27dcb93a1d3acb5f62c6254552794775ec231c3f4e257a23d04fa32cb1aa2343`).

## 4. Lớp userspace

Giai đoạn 1 (chỉ có điện + IRQ, chưa có TEE):

- `/sys/bus/platform/devices/soc:fpc1020/irq` (đọc mức) và `/proc/interrupts`
  (đếm ngắt) đủ để một daemon nhẹ biết **có ngón tay chạm** (đánh thức màn
  hình / báo "cần xác thực").
- Không dùng dữ liệu này làm xác thực sinh trắc học.

Giai đoạn 2 (xác thực thật) cần một trong hai:

- **TEE/QSEECOM**: chạy trustlet FPC của vendor qua `/dev/qseecom` (cần
  `qseecomd`/`libQSEEComAPI` tương đương — chưa có trên NovaLinux).
- **SPI trực tiếp**: dò đúng chân SPI của cảm biến rồi lái cảm biến qua
  spidev, dịch ngược giao thức FPC.

Khi có xác thực, nối vào **Settings → Face ID & mật mã** bằng cùng cổng hiện
có của Face ID (khóa màn hình, khóa ứng dụng, mã hóa tệp).

## 5. Phản hồi chạm (rung)

`/usr/bin/nova-fptouch` (nguồn `tools/fingerprint/fptouch.c`, `init` chạy nền)
đọc bộ đếm ngắt `soc:fpc1020` trong `/proc/interrupts` mỗi 40 ms; mỗi khi số
ngắt tăng, nó rung 30 ms qua `/sys/class/leds/vibrator/{duration,activate}`.
Daemon tôn trọng `/opt/state/haptics` (tắt rung trong Settings thì thôi rung).
Log: `/tmp/fptouch.log`.

## 6. Tiêu chí nghiệm thu

- [x] `dmesg` có `fpc1020_probe: ok`, không lỗi regulator/GPIO.
- [ ] Chạm ngón tay vào cảm biến: bộ đếm `grep fpc /proc/interrupts` tăng
      (kiểm tra bằng `/tmp/fpirq.sh`).
- [ ] Đọc được ID cảm biến qua bus SPI.
- [ ] Capture/matching chạy và được Settings dùng để mở khóa.
