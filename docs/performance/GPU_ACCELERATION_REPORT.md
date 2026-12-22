# GPU Acceleration Report - Adreno 612 (2026-12-22)

Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Adreno 612, kernel 4.14 KGSL,
màn hình 1080×2340 (canvas VQE 720×1560). Ngày đo: 2026-12-22 (UTC+7).
Firmware: vendor LineageOS 23.2 (`a630_sqe.fw` 36298bd5..., `a612_zap.elf`
ed92b6f1...).

## 1. Kết quả đo

| Bài đo | Kết quả |
|---|---|
| Turnip direct probe (`kgsl_vk_probe`, 64×64 clear+copy, 500 vòng) | `pixel_check=PASS`; `avg_wait_ms=0.096`; `fps=10390.4` (workload nhỏ, không phải FPS hiển thị) |
| EGL/GLES (`gles_backend_test`) | renderer `zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`; `non_black=1123200` |
| Nova UI GPU present (`gles_frame_test`) | `blit_rc=0 bad_samples=0`; CPU fallback `blit_rc=-1 fallback=OK` |
| VQE CPU (`vqg_gles_test --frames 120`) | avg 40.213 ms, **24.9 FPS**, nonblack 1.123.188 |
| VQE GPU (`VQG_BACKEND=gles --frames 120`) | avg 62.297 ms, **16.1 FPS**, nonblack 1.123.188; lệch pixel CPU 0.854% (>8/255), mean_abs 0.366 |
| GPU busy (120 frame GPU) | min 0%, avg **28.4%**, max **37%** |
| GPU clock (120 frame GPU) | `devfreq/cur_freq` = `gpuclk` = **290 MHz** (bảng tần số 845/745/700/550/435/290; chưa ramp) |
| GPU temp (`gpu-usr` zone26) | 34.4 → **36.3 °C** (avg 35.3 °C) |
| CPU baseline | GPU busy ~0%; nhiệt `gpu-usr` 33.8–34.7 °C; avg 24.9 FPS |

Ảnh so sánh CPU/GPU: `out/gpu/vqe-cpu.ppm`, `out/gpu/vqe-gpu2.ppm`,
`out/gpu/vqe-compare2.png` (lưu trên host, không đưa vào boot image).

## 2. Cách đo

```sh
# CPU / GPU render loop trên máy
cd /tmp/gpu
VQG_BACKEND=cpu  ./vqg_gles_test --frames 120 --out /tmp/gpu/bench-cpu.ppm
VQG_BACKEND=gles ./vqg_gles_test --frames 120 --out /tmp/gpu/bench-gles.ppm
# trong lúc chạy, đọc sysfs mỗi ~250 ms:
cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage
cat /sys/class/kgsl/kgsl-3d0/devfreq/cur_freq
cat /sys/class/kgsl/kgsl-3d0/gpuclk
cat /sys/class/thermal/thermal_zone26/temp   # gpu-usr
```

## 3. Giải thích / giới hạn

- GPU backend thật sự rasterize/Vulkan submit qua Turnip KGSL, nhưng đường
  VQE hiện chậm hơn CPU trên cảnh 2D nhiều primitive nhỏ (khoảng 200 draw
  call/frame + `glReadPixels` full-frame) do chi phí per-draw của Zink/Turnip
  và readback. Vì vậy CPU renderer vẫn là mặc định và fallback (`VQG_BACKEND`
  không đặt = CPU).
- `cur_freq` ở 290 MHz trong bài đo vì tải GPU chỉ ~28% busy; bảng tần số có
  tới 845 MHz. Chưa ép `force_clk_on`/min pwrlevel (không cần cho kiểm tra
  khả dụng).
- Probe 500 vòng 0.096 ms là vòng clear/copy 64×64 trong bộ nhớ; không đại
  diện cho FPS giao diện.
- Chưa có WSI/swapchain trực tiếp ra DRM; backend trả frame qua `glReadPixels`
  về canvas `fb` rồi DRM flush như cũ.
