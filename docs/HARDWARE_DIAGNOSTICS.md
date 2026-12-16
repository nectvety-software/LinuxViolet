# HARDWARE DIAGNOSTICS — bộ script chỉ-đọc

Ngày: 2026-12-16. Bộ script nằm ở `tools/diagnostics/`, chạy được trên máy
(busybox `sh`) và trong WSL (bash). Mặc định **không ghi gì lên thiết bị**:
không flash, không đổi firmware, không mount/umount, không ghi sysfs, không nạp
module.

## 1. Danh sách

| Script | Nội dung |
|---|---|
| `common.sh` | Hàm dùng chung: `section`, `rd` (đọc sysfs), `run` (chỉ chạy khi lệnh tồn tại), `hash`, `dmesg_grep` |
| `audit-kernel.sh` | `uname`, cmdline, CPU/cpufreq, config nếu kernel expose, module, subsystem PIL, dmesg lọc |
| `audit-firmware.sh` | Mount modem/btfw, đếm firmware, SHA-256 các blob chính (adsp/modem/BT/WLAN/TAS), danh sách thiếu |
| `audit-network.sh` | Interface/địa chỉ/route, wlan0, `wpa_cli status`, rfkill, bluetooth, modem/qrtr, lỗi IPA/WCSS trong dmesg |
| `audit-audio.sh` | `/proc/asound/cards`, PCM, `/dev/snd`, tên mixer (`tinymix`), trạng thái playback, dmesg codec |
| `audit-camera.sh` | `/dev/video*`, tên V4L2/subdev, flash/torch LED, `camctl nodes/caps` (không stream), dmesg |
| `audit-sensors.sh` | IIO device + thuộc tính, input device, SSC/SLPI, `/sys/class/sensors`, dmesg |
| `audit-power.sh` | power_supply, thermal_zone, cpufreq, `/sys/power/state`, suspend_stats, uptime/loadavg |
| `audit-hardware.sh` | Chạy tất cả ở trên, in tóm tắt |
| `generate-report.sh [OUTDIR]` | Chạy tất cả và ghi log vào `OUTDIR` (mặc định `/tmp/nova-hw-audit-<timestamp>`), sinh `summary.md` |

## 2. Cách dùng

Trên máy:

```sh
# chạy trực tiếp
sh /tmp/diagnostics/audit-hardware.sh

# bỏ phần dmesg (ring buffer có thể đã bị ghi đè)
sh /tmp/diagnostics/audit-hardware.sh --no-dmesg

# lưu báo cáo
sh /tmp/diagnostics/generate-report.sh /tmp/audit
cat /tmp/audit/summary.md
```

Từ PC (SSH):

```powershell
$env:PHONE_HOST="192.168.0.7"
D:\Program\Python\python.exe tools/ssh-exec.py put diagnostics.tar.gz /tmp/diagnostics.tar.gz
D:\Program\Python\python.exe tools/ssh-exec.py run "cd /tmp && tar xzf diagnostics.tar.gz && sh diagnostics/generate-report.sh /tmp/audit"
D:\Program\Python\python.exe tools/ssh-exec.py get /tmp/audit/summary.md out\audit-summary.md
```

Trong WSL (không cần thiết bị):

```sh
cd tools/diagnostics && sh audit-hardware.sh --no-dmesg
```

## 3. Nguyên tắc an toàn

- Chỉ đọc: `cat`, `ls`, `grep`, `ip`, `wpa_cli status`, `tinymix` (không set),
  `camctl nodes/caps` (không bringup/capture), `rfkill list`.
- Mỗi lần đọc sysfs và mỗi lệnh chạy qua `timeout` (2 s / 8 s) khi máy có
  `timeout`: một số thuộc tính như `/sys/power/wakeup_count` có thể chặn vô
  hạn trên kernel này, audit không được phép treo vì nó.
- Không chạy `camctl capture`/`bringup` (có thể treo kernel), không ghi
  `/dev/mmcblk*`, không `dd`, không `mount`, không copy firmware.
- `generate-report.sh` chỉ ghi vào thư mục output do người dùng chỉ định
  (mặc định `/tmp` trên máy hoặc WSL) — không ghi vào phân vùng hệ thống.
- Lệnh không tồn tại được báo `(missing: ...)`, không tự cài package.
- Nếu máy treo khi đang chẩn đoán: giữ serial, khởi động lại bằng phím nguồn
  giữ ~10 s; không rút nguồn đột ngột khi đang ghi.

## 4. Đọc kết quả

- `== <section> ==` là nhóm; dòng `key=value` là dữ liệu sysfs.
- `(missing: cmd)` = công cụ không có trên máy, không phải lỗi phần cứng.
- `(no ...)` = node/kernel object không tồn tại ở thời điểm chạy.
- dmesg có thể đã mất log boot do ring buffer xoay vòng; muốn có log boot
  đầy đủ cần serial console hoặc tăng `log_buf_len` khi build kernel.
- Mã thoát: luôn 0 trừ khi script không mở được output directory.

## 5. Liên kết

- Trạng thái phần cứng: `HARDWARE_AUDIT.md`.
- Ma trận kernel: `KERNEL_DRIVER_MATRIX.md`.
- Kế hoạch test thủ công: `HARDWARE_TEST_PLAN.md`.
