# QEAF Core + GPU Acceleration v1.0 - M0 Architecture Audit

Ngày: 2026-12-22. Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Adreno 612,
1080×2340 60 Hz, kernel Linux 4.14 (vendor Qualcomm).

Trạng thái: **M0 - audit**. Không có GPU initialization, command submission
hay benchmark nào được tuyên bố trong tài liệu này.

## 1. Phương pháp

- Đọc trực tiếp mã nguồn hai repo LinuxViolet và VQEAFEngine, kernel `.config`,
  device tree và sysfs của máy.
- Phân loại trạng thái theo yêu cầu: `IMPLEMENTED`, `BUILT`, `TESTED`,
  `VERIFIED ON HARDWARE`, `DEGRADED`, `BLOCKED`, `NOT IMPLEMENTED`.
- Nhánh làm việc: vẫn ở `feature/rust-native-userspace` (không tạo
  `feature/qeaf-core-gpu-acceleration-v1`) vì working tree đang được nhiều
  agent dùng chung trên một cây; đổi HEAD giữa chừng có thể làm lẫn commit.

## 2. Tóm tắt điều hành

| Thành phần chiến lược | Hiện trạng thật |
|---|---|
| QEAF Core (kernel ARM64 riêng) | **NOT IMPLEMENTED** - chưa tồn tại; hệ đang chạy Linux 4.14 + Nova Native Userspace (Rust) |
| QEAF GPU Subsystem | **NOT IMPLEMENTED** - kernel dùng KGSL của Qualcomm |
| QEAF Graphics Stack | **PARTIAL** - có lớp render backend trong VQEAFEngine + backend GLES scaffold của VQE (`vqg_gles.c`) |
| Adreno 612 driver | **BLOCKED** - chỉ có KGSL downstream; Mesa/Freedreno cần `drm/msm` GPU |
| VQEAFEngine GPU backend | **BLOCKED** - ABI chỉ có `blit_pixels`; `backend_gpu.h` là stub `QEAF_RENDER_UNSUPPORTED` |
| CPU renderer | **IMPLEMENTED / TESTED** - phải giữ làm fallback |

Không có thành phần nào của "QEAF Core" (kernel riêng, MMU, scheduler,
interrupt, GPU subsystem) đã được viết trong repo này.

## 3. Audit từng repository

### 3.1 LinuxViolet (mã nguồn OS hiện tại)

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| Kernel | Linux 4.14.357 (vendor Qualcomm) | `uname -r` trên máy |
| GPU kernel driver | KGSL downstream | `CONFIG_QCOM_KGSL=y`, `/dev/kgsl-3d0`, `drivers/gpu/msm` |
| DRM | MSM/SDE chỉ display | `CONFIG_DRM_MSM=y`, `CONFIG_DRM_MSM_DSI_STAGING=y` |
| GPU DT node | Có | `sm6150-gpu.dtsi: msm_gpu: qcom,kgsl-3d0@5000000`, `kgsl-iommu`, `pil_gpu` |
| GPU firmware | Qualcomm blob | `a630_sqe.fw` và các `*.fw` được nhắc trong `drivers/gpu/msm` |
| GPU userspace | Không có | rootfs legacy không có Mesa/GLES/Vulkan; Mesa softpipe musl là bản tự build, không phải GPU |
| Nova Native Userspace (Rust) | Chạy thật | init/service/console/mixer/BT MGMT/telephony skeleton/QMI |
| Alpine dependency | Đã loại khỏi image native | initramfs không có `.apk`, BusyBox hay `ld-musl` Alpine |

### 3.2 VQEAFEngine

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| Render backend interface | Có | `framework/render/{qeaf_render.h,backend_soft.h,backend_gpu.h}` |
| GPU backend | Stub | `backend_gpu.h` trả `QEAF_RENDER_UNSUPPORTED` |
| ABI graphics primitive | Chỉ `blit_pixels` (RGB565) | `qeaf_api.h` v6-v10 |
| 2D renderer | CPU fixed-point | `qeaf_game.h` |
| 3D renderer | CPU Q16.16 rasterizer | `qeaf_game3d.h` (`qeaf_g3_present` line 1154) |
| Entry points game | `qeaf_g_begin` | `qeaf_game.h:1288` |
| Test render backend | NOT TESTED | cần SDK toolchain (zig) chưa cài trong WSL |
| Vulkan/GLES backend | Không có | ABI không expose GL/Vulkan/EGL cho module QEN |

### 3.3 Phần cứng Adreno 612 (thực tế)

- Thuộc dòng **a6xx** của Adreno (Mesa Freedreno/Turnip hỗ trợ a6xx khi kernel có
  `drm/msm` GPU).
- Kernel violet: KGSL (`drivers/gpu/msm`, `adreno_a6xx*`, `a6xx_reg.h`) + IOMMU
  (`qcom,kgsl-iommu`), firmware Qualcomm.
- `drm/msm` trong kernel này có thư mục `adreno` nhưng GPU đang bị KGSL chiếm;
  cấu hình không dùng drm/msm GPU cho hệ điều hành này.
- Không có thông số clock/voltage được hardcode trong tài liệu này; KGSL sysfs
  trên máy báo `Adreno612v1`, `freq 290 MHz`, `max 845 MHz`,
  `governor msm-adreno-tz`.

## 4. Capability matrix

| Năng lực | Phần cứng | Driver Linux | QEAF Core | Trạng thái |
|---|---|---|---|---|
| GPU discovery | Có | KGSL | Không | NOT IMPLEMENTED |
| GPU memory manager | Có (IOMMU) | KGSL kgsl_iommu | Không | NOT IMPLEMENTED |
| GPU context | Có | KGSL | Không | NOT IMPLEMENTED |
| Command submission | Có | KGSL | Không | NOT IMPLEMENTED |
| Interrupt | Có | KGSL | Không | NOT IMPLEMENTED |
| Firmware loading | Có | KGSL/PIL | Không | NOT IMPLEMENTED |
| GPU power/clock | Có | KGSL devfreq | Không | NOT IMPLEMENTED |
| GPU fault/reset | Có | KGSL | Không | NOT IMPLEMENTED |
| Userspace GLES | Không (cho KGSL) | Không | Không | BLOCKED |
| Vulkan | Không | Không | Không | BLOCKED |

## 5. Dependency graph: Linux -> QEAF Core

Để "QEAF Core không phụ thuộc Linux Kernel" phải thay toàn bộ các tầng sau:

```text
QEAF applications
  -> QEAF runtime (modules QEN, ABI v2-v10)
    -> QEAF Graphics Stack (userspace)          [PARTIAL]
      -> QEAF GPU userspace driver              [NOT IMPLEMENTED]
        -> QEAF Core GPU subsystem              [NOT IMPLEMENTED]
          -> QEAF Core kernel (ARM64)           [NOT IMPLEMENTED]
            -> boot chain Qualcomm XBL/ABL      [không thể thay]
```

Các dependency Linux hiện tại mà QEAF Core sẽ phải thay (mỗi mục là một subsystem
kernel thật):

1. Boot/initramfs, ELF loader, syscall.
2. MMU/page tables, process/scheduler, signals.
3. Interrupt controller GIC, timers, clocks, PMIC/RPMh.
4. DMA, arm-smmu IOMMU.
5. Device model, DT parsing, driver binding.
6. Display (MSM SDE/DSI) - hiện là đường hiển thị duy nhất.
7. Touch (evdev), storage (sdhci + ext4), USB (dwc3 + gadget), power/charger.
8. KGSL GPU driver + firmware PIL.
9. Networking (wlan, qrtr, ipa).

## 6. API/ABI compatibility

- **QEAF native ABI** đang là v2-v10 và đã đóng băng theo prefix; không được đổi
  signature. Bất kỳ GPU API nào cũng phải là bảng mới (v11+) hoặc lớp
  OS-owned, giữ app cũ chạy nguyên.
- **Render backend** của VQEAFEngine đã có interface; backend GPU chỉ được
  triển khai khi OS cung cấp GPU API thật, không được giả lập.
- **CPU renderer** là bắt buộc làm fallback; mọi thay đổi phải giữ nó.

## 7. Milestones

| Milestone | Trạng thái | Ghi chú |
|---|---|---|
| M0 Audit | **IMPLEMENTED** (tài liệu này) | |
| M1 QEAF Core GPU foundation | **BLOCKED** | chưa có QEAF Core kernel; hạ tầng GPU hiện có là KGSL |
| M2 GPU driver framework | **BLOCKED** | phụ thuộc M1 |
| M3 Adreno 612 bring-up | **BLOCKED** | cần kernel/HAL riêng; firmware Qualcomm |
| M4 First GPU command submission | **BLOCKED** | phụ thuộc M3 |
| M5 QEAF GLES backend | **DEGRADED** | `vqg_gles.c` mới là scaffold, chạy host llvmpipe, chưa vào VQE |
| M6 VQEAFEngine GPU 2D | **BLOCKED** | backend_gpu stub |
| M7 VQEAFEngine GPU 3D | **BLOCKED** | |
| M8 GPU optimization | **BLOCKED** | |
| M9 Vulkan evaluation | **BLOCKED** | không có Vulkan driver |
| M10 LinuxViolet integration | **PARTIAL** | Nova Native Userspace chạy trên Linux, chưa có QEAF Core |

## 8. Blockers

1. **Không có QEAF Core kernel**: viết kernel ARM64 mới + driver cho SM6150 là
   dự án nhiều năm; chưa có dòng code nào trong repo.
2. **Không có GPU driver ngoài KGSL**: Adreno 612 cần command processor/firmware
   bring-up; tài liệu mở (Freedreno/Turnip) giả định `drm/msm`.
3. **Firmware Qualcomm**: không thể phân phối lại; phải lấy từ phân vùng trên máy.
4. **Không có môi trường test QEMU ARM64 cho QEAF Core** (chưa có QEAF Core để
   boot).
5. **Thiết bị thật**: USB/COM chập chờn; cần phương án recovery trước khi flash.

## 9. Chiến lược kiểm thử

- QEMU ARM64 `virt` cho QEAF Core khi có kernel (hiện chưa có).
- GPU mock chỉ để test interface, **không** báo cáo là tăng tốc GPU.
- Trên máy thật: chỉ test GPU sau khi có driver và recovery; benchmark CPU vs
  GPU trên cùng workload.

## 10. Bước tiếp theo khả thi trong môi trường này

1. Tiếp tục hoàn thiện **userspace graphics stack** (VQE GLES backend, render
   backend interface) trên Linux - giá trị thực, không cần kernel mới.
2. Nếu muốn QEAF Core thật: prototype từng bước một **kernel ARM64 tối giản**
   chạy trên QEMU virt (boot, MMU, interrupt, scheduler), tách hẳn khỏi điện
   thoại; không thay kernel của violet khi chưa có recovery.
3. Giữ nguyên CPU renderer và không tuyên bố GPU acceleration khi chưa có M4
   verified on hardware.

## 11. Rủi ro

- Thay kernel thiết bị = mất boot (chỉ recovery/fastboot cứu được).
- Viết kernel mới + driver GPU là khối lượng ngoài một phiên; rủi ro tuyên bố
  sai nếu dùng stub.
- Firmware/clock/thermal nếu điều khiển sai có thể làm hỏng GPU hoặc quá nhiệt.
