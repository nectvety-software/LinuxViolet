# Audit & tối ưu GPU/CPU — 2026-12-31

Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Kryo 460 (2 Gold + 6 Silver),
Adreno 612, kernel 4.14.357 vendor (`4.14.357-openela-perf-ge03e5ba22586-dirty`),
rootfs initramfs (RAM). Mọi kết luận dưới đây dựa trên output lệnh chạy thật
trên máy ngày 2026-12-31 (qua SSH `root@192.168.42.1`).

## 0. Tóm tắt

| Việc | Kết quả |
|---|---|
| GPU Adreno 612 (KGSL) | **Đã hoạt động** sau khi đưa firmware vào `/lib/firmware` |
| Vulkan (Turnip over KGSL) | **Đã hoạt động**: `pixel_check=PASS`, 200 submit trung bình 0,718 ms (~1393 fps), `gpubusy` tăng |
| OpenGL ES/EGL | **ĐÃ MỞ KHOÁ 2027-01-01**: không cần `freedreno` — GLES chạy qua **Mesa Zink** trên Turnip-KGSL (EGL 1.5 + `OpenGL ES 3.2 Mesa 26.3.2`, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612)`); UI vẫn mặc định CPU vì đường GPU chậm hơn (xem §6) |
| Hiển thị DRM/KMS (SDE) | **Đang chạy**: `card0`, `renderD128`, `sde-crtc-0..2`, `DSI-1`; shell vẽ dumb buffer (CPU) |
| CPU cpufreq | **Lỗi đã sửa**: `scaling_min_freq` bị ghim bằng `max` sau khi app bị kill giữa boost → CPU luôn ở xung max |
| Thermal | Bình thường: SoC/GPU 35–41 °C, trip `passive` 125 °C (`gpu-step` 95 °C) |

## 1. Command pack chẩn đoán (chạy trên máy)

```sh
# --- Hiển thị / DRM-KMS ---
ls -l /dev/dri/ /sys/class/drm/
cat /proc/cmdline | tr ' ' '\n' | grep -i msm_drm
dmesg | grep -iE 'msm_atomic_commit.*ERROR|sde error' | wc -l
ls -l /sys/class/kgsl/kgsl-3d0 /dev/kgsl-3d0

# --- GPU firmware ---
ls -l /lib/firmware/a630_sqe.fw /lib/firmware/a612_zap.* /lib/firmware/a612_rgmu.bin
dmesg | grep -iE 'kgsl|a630|a612_zap|request_firmware'

# --- GPU devfreq / tải ---
K=/sys/class/kgsl/kgsl-3d0
cat $K/gpuclk $K/gpubusy $K/devfreq/governor $K/devfreq/available_frequencies
cat $K/devfreq/cur_freq

# --- Vulkan/Turnip (probe có sẵn trong rootfs mới) ---
gpu-vk-probe            # wrapper: cd /usr/lib && kgsl_vk_probe
# hoặc bản /tmp: cd /tmp/gpu/usr/lib && LD_LIBRARY_PATH=. /tmp/gpu/usr/bin/kgsl_vk_probe

# --- CPU ---
nproc; cat /sys/devices/system/cpu/cpu0/cpu_capacity /sys/devices/system/cpu/cpu6/cpu_capacity
for p in /sys/devices/system/cpu/cpufreq/policy*; do
  echo "$p gov=$(cat $p/scaling_governor) cur=$(cat $p/scaling_cur_freq) min=$(cat $p/scaling_min_freq) max=$(cat $p/scaling_max_freq)"
  cat $p/schedutil/up_rate_limit_us $p/schedutil/down_rate_limit_us $p/schedutil/hispeed_freq $p/schedutil/hispeed_load
done
for z in /sys/class/thermal/thermal_zone*; do
  echo "$(cat $z/type) $(cat $z/temp)"
done | grep -E 'gpu|cpu'
```

## 2. Bảng trạng thái

### A. Hiển thị (DRM/KMS)

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| `/dev/dri/card0`, `renderD128` | ĐẠT | `ls -l /dev/dri/` → `card0` 226,0; `renderD128` 226,128 |
| SDE CRTC + connector | ĐẠT | `/sys/class/drm/` có `sde-crtc-0..2`, `card0-DSI-1`, `card0-DP-1`; cmdline `msm_drm.dsi_display0=dsi_nt36672a_shenchao_vid_display` |
| Renderer của UI | CPU (dumb buffer) | `nova-ui.c` dùng `DRM_IOCTL_MODE_CREATE_DUMB` + blit; không có GL/VK trong shell |
| Lỗi SDE lẻ tẻ | Vô hại | 24 dòng `failed to dispatch commit to any CRTC` + HDR `-524` dồn trong một burst tại giây 388 (một app thử atomic commit khi không đổi CRTC); màn hình không ảnh hưởng |

### B. Tăng tốc 3D/Compute (Adreno 612)

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| KGSL kernel driver | ĐẠT | `/dev/kgsl-3d0`; `gpuclk=290000000`; `devfreq` 290→845 MHz, governor `msm-adreno-tz` |
| Firmware `a630_sqe.fw` | **THIẾU → ĐÃ SỬA** | Trước: `request_firmware(a630_sqe.fw) failed: -11`, `vkEnumeratePhysicalDevices rc=-3`. Sau khi chép vào `/lib/firmware`: hết lỗi |
| Firmware `a612_zap.*` | **THIẾU → ĐÃ SỬA** | Sau khi chép: `subsys-pil-tz ... a612_zap: loading ... Brought out of reset` |
| Firmware `a612_rgmu.bin` | **THIẾU → ĐÃ SỬA** | Đã chép cùng bộ (3.072 B) |
| Mesa Turnip (Vulkan, backend KGSL) | ĐẠT | `kgsl_vk_probe`: `vkCreateInstance rc=0` (1.4.363), `pixel_check=PASS`, `iterations=200 avg_wait_ms=0.718 fps=1393.0`, `gpubusy=1048187132` |
| Mesa freedreno (gallium GLES/EGL) | KHÔNG KHẢ THI | Driver gallium `freedreno` cần `drm/msm` GPU (kernel này chỉ có KGSL). **Không cần**: GLES/EGL đi qua Zink + Turnip — xem §6 |
| Mesa Zink (GLES/EGL trên Turnip-KGSL) | **ĐẠT (2027-01-01)** | `egl_info`: EGL 1.5, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`, `GL_VERSION=OpenGL ES 3.2 Mesa 26.3.2`, FBO clear+readback đúng pixel; `VQG_BACKEND=gles gles_frame_test` → `blit_rc=0 bad_samples=0`; `VQG_BACKEND=gles vqg_gles_test` → 60 frame, 21–24 FPS ở 720×1560. Lưu ý: trước đó test chạy **thiếu `VQG_BACKEND=gles`** (mặc định CPU) nên in `backend=cpu blit_rc=-1 fallback=OK` — không phải lỗi EGL |
| WSI (swapchain/display) | CHƯA CÓ | Turnip chạy compute/offscreen; chưa nối dma-buf sang KMS |

### C. CPU (Kryo 460)

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| 8 nhân, 2 cluster | ĐẠT | `nproc=8`; `policy0` cpu 0–5 (Silver, cap 510, 300 MHz–1.7088 GHz), `policy6` cpu 6–7 (Gold, cap 1024, 300 MHz–2.016 GHz) |
| Governor | ĐẠT | `schedutil` cả 2 policy (init đặt sẵn) |
| **Ghim xung min=max** | **LỖI → ĐÃ SỬA** | Trước: `scaling_min_freq=scaling_max_freq=max` (1708800/2016000) → CPU luôn max. Nguyên nhân: `nv_cpu_boost()` lưu min cũ rồi nâng lên max 180 ms; nếu app bị kill giữa boost, min kẹt ở max; lần boost sau lưu "min cũ" = max → khôi phục về max vĩnh viễn |
| Thang xung theo tải | ĐẠT sau sửa | Idle: `policy0=1209600`, `policy6=300000`; chạy busy 1 nhân: `policy6=2016000`; hết tải: `policy6=1363200` |
| schedutil tunables | ĐẠT | `up_rate_limit_us=0`, `down_rate_limit_us=2000`, `hispeed_freq` 1.2096 GHz (Silver) / 1.8 GHz (Gold), `hispeed_load=90` — ghi được qua sysfs |
| Thermal | ĐẠT | `gpu-usr=36.0°C`, `cpu-1-0-usr=36.6°C`, `cpuss-0-usr=37.8°C`; trip `passive` 125 °C (`gpu-step` 95 °C); không throttle |

## 3. Thay đổi đã áp dụng

### 3.1 `build/make_rootfs.sh` — firmware GPU + runtime Turnip

- Chép `a630_sqe.fw`, `a612_rgmu.bin`, `a612_zap.*` từ
  `/root/build/lineage-vendor/fw/` vào `/lib/firmware` (tổng ~64 KB).
- Đóng gói Turnip staging (`/root/build/gpu-stage`, đã strip) vào rootfs:
  `libvulkan_freedreno.so`, `libvulkan.so.1.4.363`, `libgallium-26.3.2.so`,
  `libEGL.so.1`, `libGLESv2.so.2`, `libdrm.so.2` (symlink version),
  `/usr/bin/kgsl_vk_probe`, `/usr/bin/gpu-vk-probe` (wrapper `cd /usr/lib`),
  ICD `/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json`. Nén ~4,1 MB (xz).
- **Rollback:** gỡ 2 block "Adreno 612 GPU firmware" và "Turnip ... runtime"
  khỏi `make_rootfs.sh` rồi build lại; rootfs cũ không đổi gì (chỉ thêm file,
  không sửa file hệ thống).

### 3.2 `rootfs-overlay/init` — hồi phục CPU + tuning + env Vulkan

```sh
for p in policy0 policy6; do
    b=/sys/devices/system/cpu/cpufreq/$p
    [ -f "$b/cpuinfo_min_freq" ] && cat "$b/cpuinfo_min_freq" > "$b/scaling_min_freq"
    echo 0    > "$b/schedutil/up_rate_limit_us"
    echo 2000 > "$b/schedutil/down_rate_limit_us"
done
echo 1209600 > .../policy0/schedutil/hispeed_freq
echo 1800000 > .../policy6/schedutil/hispeed_freq
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json
export VK_ICD_FILENAMES=$VK_DRIVER_FILES
```

- **Rollback:** xoá block trên khỏi `rootfs-overlay/init` (trước dòng
  `[ -e /sys/class/backlight/...`).

### 3.3 `tools/ui-kit/nova-ui.c` — `nv_cpu_boost()` tự chữa

Khi lưu `scaling_min_freq` cũ, nếu giá trị ≥ `scaling_max_freq` (dấu hiệu
kẹt do app trước bị kill giữa boost) thì lưu `cpuinfo_min_freq` làm đích
khôi phục. Hết boost → trả về 300 MHz thay vì giữ max.

- **Rollback:** `git checkout -- tools/ui-kit/nova-ui.c` (hoặc revert hunk
  trong `nv_cpu_boost`).

### 3.4 Trạng thái runtime hiện tại của máy (chưa flash)

- Đã đẩy trực tiếp vào RAM: `/lib/firmware/a6*`, `/tmp/gpu/` (stack Turnip).
- Đã ghi trực tiếp sysfs: `scaling_min_freq=300000`, schedutil tuning.
- `out/vqe/*.vqe` + `/root/build/vqe-osui/lib/libnova-ui.a` đã rebuild với bản vá.
- `initramfs.cpio.lzma` mới (có firmware + Turnip) đã build ở WSL; **chưa flash
  boot/rootfs** — cần người dùng xác nhận.

## 4. Tiêu chí nghiệm thu (đã kiểm chứng)

| Tiêu chí | Kết quả | Bằng chứng |
|---|---|---|
| `ls /dev/dri/` có `card0` + `renderD128` | ĐẠT | `ls -l /dev/dri/` |
| dmesg không thiếu firmware / lỗi khởi tạo GPU | ĐẠT sau khi chép firmware | `a612_zap: Brought out of reset`; không còn `request_firmware ... failed` |
| Renderer GPU = Adreno 612 (không llvmpipe) | ĐẠT cho Vulkan và GLES | `kgsl_vk_probe` `pixel_check=PASS`, `avg_wait_ms=0.718`, `gpubusy` tăng; `egl_info`/`vqg_gles_test`/`gles_frame_test` với `VQG_BACKEND=gles` → `zink Vulkan 1.3(Turnip Adreno (TM) 612)` (§6) |
| CPU xung tăng/giảm theo tải, không throttle sớm | ĐẠT sau sửa | Idle 300 MHz/1.2 GHz ↔ tải 2.016 GHz; nhiệt 36–41 °C, trip 125 °C |

## 5. Việc còn lại (không nằm trong lần này)

1. **Compositor 60 FPS bằng GPU**: `nova-shell` vẫn blit CPU vào DRM dumb
   buffer. Muốn GPU cần renderer Vulkan/Turnip + trình bày frame (dma-buf →
   KMS hoặc `VK_KHR_display`), là thay đổi lớn ở `nova-ui.c`/VQE display.
2. **Flash rootfs mới** (firmware + Turnip + init mới) — chỉ sau khi người
   dùng xác nhận; hiện các thay đổi runtime nằm trong RAM, mất khi reboot.
3. Turnip chưa có WSI/swapchain; probe hiện là offscreen + readback.

## 6. Cập nhật 2027-01-01 — OpenGL ES / EGL đã mở khoá qua Zink

Kết luận «GLES/EGL không khả thi» ở §2.B chỉ đúng cho **gallium `freedreno`**
(cần `drm/msm` GPU). Mesa 26.3.2 trong rootfs được build với
`-Dgallium-drivers=zink -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl
-Degl=enabled -Dgles2=enabled`, nên GLES/EGL chạy được qua **Zink** trên
**Turnip-KGSL** mà không cần driver kernel mới. Các test cũ báo
`backend=cpu blit_rc=-1 fallback=OK` vì chạy **không đặt `VQG_BACKEND=gles`**
(backend mặc định là CPU) — không phải lỗi EGL.

Đã port backend GLES đầy đủ và các probe từ nhánh backup `08f005c` vào `main`
(`tools/vqgraphies/src/vqg_gles.{c,h}`, hook `c->gpu` trong
`vqe_display.c`/`vqe_draw.c`/`vqe_font.c`/`vqe_internal.h`, hook
`NOVA_UI_GLES` trong `nova-ui.c`, `tools/gpu/{build_vqg_gles.sh, vqg_gles_test.c,
gles_frame_test.c, kgsl_vk_probe.c, stage_gpu_runtime.sh}`; tài liệu build:
`docs/GPU_ACCELERATION_AARCH64.md`, số đo: `docs/performance/GPU_ACCELERATION_REPORT.md`).

Kết quả chạy trên điện thoại (2027-01-01; đo trước flash trên boot `6654902e…`
với probe ở `/tmp`, sau đó lặp lại trên boot `4e06d4cb…` đã đưa probe vào
`/usr/bin` — `egl_info` và `VQG_BACKEND=gles gles_frame_test` PASS, entry
`CHANGELOG/2027-01-01.md` 17:00):

| Phép thử | Lệnh | Kết quả |
|---|---|---|
| EGL client + devices | `STAGES=2 /tmp/egl_info` | 1 device `drm=/dev/dri/card0 render=/dev/dri/renderD128 driver=msm_drm` |
| EGL display + context | `EGL_PLATFORM=surfaceless STAGES=5 /tmp/egl_info` | EGL 1.5 Mesa, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM) 612 (MESA_TURNIP))`, `GL_VERSION=OpenGL ES 3.2 Mesa 26.3.2`, `max_tex=16384`, readback `64,128,191,255` → `EGL_GL_OK` |
| Nova UI present hook | `VQG_BACKEND=gles gles_frame_test` | `backend=gles renderer=zink Vulkan 1.3(Turnip Adreno (TM) 612 …) blit_rc=0 bad_samples=0` |
| VQE GLES backend | `VQG_BACKEND=gles vqg_gles_test` | `frames=60 avg_ms=41.6–47.5 fps=21–24 nonblack=1123188` (720×1560) |
| So sánh CPU | `VQG_BACKEND=cpu vqg_gles_test` | `frames=60 avg_ms=14.5 fps=68.8` |

- Chỉ cần `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json`
  (init đã export `VK_DRIVER_FILES`/`VK_ICD_FILENAMES`); **không cần**
  `EGL_PLATFORM` hay `GALLIUM_DRIVER`/`MESA_LOADER_DRIVER_OVERRIDE` (mặc định
  tự chọn Zink).
- **UI vẫn mặc định CPU**: đường GPU qua Zink+readback chậm hơn CPU
  (21–24 FPS so với 69 FPS trên cảnh test 720×1560 vì ~200 draw call/frame +
  `glReadPixels` toàn khung). `VQG_BACKEND=gles` bật GPU cho VQE (cây có
  `VQE_NODE_PATH` tự fallback CPU toàn frame); build tĩnh không định nghĩa
  `VQG_ENABLE_GLES`/`NOVA_UI_GLES` nên shell/apps vẫn CPU như cũ. Muốn UI 60 FPS
  bằng GPU cần trình bày trực tiếp dma-buf → KMS (hoặc `VK_KHR_display`) thay
  cho readback — vẫn nằm trong §5 mục 1.
- Ba probe `vqg_gles_test`, `gles_frame_test`, `egl_info` được build bởi
  `tools/gpu/build_vqg_gles.sh` (aarch64 musl dynamic, `-DVQG_ENABLE_GLES`)
  và (khi có trong `out/gpu`) được `build/make_rootfs.sh` chép vào `/usr/bin`
  cạnh `kgsl_vk_probe`/`gpu-vk-probe`.
