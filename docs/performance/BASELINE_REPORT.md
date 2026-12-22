# BASELINE_REPORT - QEAF GPU Acceleration & Game Performance v1.0

Ngày: 2026-12-21. Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Adreno 612,
1080×2340 60 Hz, kernel Linux 4.14.

Trạng thái: **M0 - audit và baseline**. Các số đo cần thiết bị được đánh dấu
**NOT TESTED**; không có số liệu nào được tự tạo.

## 1. Cách thực hiện

- Đọc trực tiếp kernel `.config`, sysfs/rootfs của máy, và hai repo
  LinuxViolet / VQEAFEngine.
- Không giả định device node tồn tại: mọi kết luận dưới đây hoặc có log đo
  trên máy (khi thiết bị kết nối), hoặc là trạng thái mã nguồn.
- Nhánh làm việc: vẫn ở `feature/rust-native-userspace` thay vì tạo
  `feature/qeaf-gpu-acceleration-v1`, vì working tree đang được nhiều agent
  cùng dùng trên một cây; đổi HEAD giữa chừng có thể làm lẫn commit của họ.
  Việc tạo nhánh có thể làm sau khi các thay đổi hiện tại được chốt.

## 2. Audit LinuxViolet

### 2.1 Kernel

| Hạng mục | Trạng thái | Bằng chứng |
|---|---|---|
| KGSL (Adreno downstream) | **Có** | `CONFIG_QCOM_KGSL=y`, `CONFIG_QCOM_KGSL_IOMMU=y` trong `/root/build/violet-kernel/.config` |
| DRM/MSM | **Có, chỉ display** | `CONFIG_DRM_MSM=y`, `CONFIG_DRM_MSM_DSI_STAGING=y` |
| drm/msm GPU (a6xx) | **Không** | driver GPU của kernel này là KGSL (`drivers/gpu/msm`) |
| GPU devfreq / thermal | **Có node** | `/sys/class/kgsl/kgsl-3d0/devfreq`, `/temp`, `gpu_busy_percentage` |

### 2.2 Device node quan sát trên máy

| Node | Hiện diện |
|---|---|
| `/dev/kgsl-3d0` | **Có** |
| `/dev/dri/card0` | **Có** (display) |
| `/dev/dri/renderD128` | **Có** |
| `/dev/fb0` | **Không** (kernel không tạo fbdev; UI dùng DRM trực tiếp) |

### 2.3 Userspace graphics

| Thành phần | Trạng thái |
|---|---|
| Mesa / libEGL / libGLES / libvulkan trong rootfs legacy | **Không có** (đã dò toàn rootfs) |
| Mesa softpipe tự build cho aarch64 musl | **Có** (`libEGL`, `libGLESv2`, `libgallium` 26.3.2) — đóng trong initramfs native |
| musl động tự quản lý | **Có** (`ld-musl-aarch64.so.1` + `libc.so`, relink bằng GNU ld để export symbol) |
| Vulkan loader / ICD | **Không có** |
| GPU ICD | **Không có** |
| Biến môi trường graphics | Không đặt gì đặc biệt |

Kết luận: **kernel có GPU driver (KGSL) nhưng không có userspace GPU driver
tương thích.** Mesa Freedreno/Turnip cần `drm/msm` GPU; KGSL không tương thích
và backend KGSL cũ của Mesa đã bị xoá. Chi tiết: `docs/GPU_ACCELERATION_AUDIT.md`.

## 3. Audit VQEAFEngine

| Hạng mục | Trạng thái |
|---|---|
| Lớp render backend | **Có sẵn**: `framework/render/qeaf_render.h`, `backend_soft.h`, `backend_gpu.h` |
| GPU backend | **Stub**: trả `QEAF_RENDER_UNSUPPORTED` cho tới khi OS có GPU API |
| API ABI | `blit_pixels` RGB565 là primitive đồ họa duy nhất (v6–v10) |
| 2D game | `qeaf_game.h` - software rasterizer fixed-point |
| 3D game | `qeaf_game3d.h` - software rasterizer Q16.16 (mesh, billboard, depth) |
| Game loop | app tự giữ state; host gọi `on_input`/`on_tick`; `render()` mỗi tick |
| Audio | chưa có entry audio trong ABI v6–v10 |
| Test render backend | **NOT TESTED**: `test_render_backend` cần SDK toolchain (zig) chưa cài |

Các điểm vào đã kiểm tra trong mã nguồn: `qeaf_g_begin` (`qeaf_game.h:1288`),
`qeaf_g3_present` (`qeaf_game3d.h:1154`), dùng trong các demo
`game-qeapp-native`, `flappy-bird-qeapp-native`, `game3d-qeapp-native`…

## 4. Baseline benchmark

**NOT TESTED** - chưa có kết nối ổn định tới thiết bị và chưa có GPU userspace
hoạt động. Bảng dưới là khung sẽ đo, không phải kết quả:

| Chỉ số | Cách đo dự kiến | Kết quả |
|---|---|---|
| FPS trung bình / 1% low / frame time | `qeaf-render-info` (sẽ làm) + log app | NOT TESTED |
| CPU utilization | `/proc/stat`, `/proc/<pid>/stat` | NOT TESTED |
| GPU utilization | `/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage` | NOT TESTED |
| RAM | `/proc/meminfo` | NOT TESTED |
| GPU memory | kgsl sysfs | NOT TESTED |
| Nhiệt độ SoC / throttling | `/sys/class/thermal/thermal_zone*/temp`, cpufreq | NOT TESTED |
| Rendering latency, load time | instrument trong app | NOT TESTED |

## 5. Kết luận M0 và blocker

1. **Blocker cấp kernel:** Adreno 612 chỉ có KGSL; Mesa/Freedreno/Turnip cần
   `drm/msm` GPU. Không viết lại kernel driver trong dự án này → không thể có
   GPU acceleration thật trên máy ở thời điểm hiện tại.
2. **Không có GPU userspace nào trong hệ thống cũ** để so sánh; mọi đường GPU
   đều là mới.
3. **Mesa softpipe** đã build được cho aarch64 musl và đóng vào initramfs; đây
   là software rasterizer (không phải GPU) để phát triển backend GLES trước.
4. **QEAF Engine** đã có sẵn lớp render backend; GPU backend cần OS API (ABI
   mới) chứ không thể tự gọi GL/Vulkan trong module QEN.

## 6. Trạng thái milestone

| Milestone | Trạng thái |
|---|---|
| M0 audit | **XONG** (tài liệu này) |
| M1 Adreno driver | **BLOCKED** - KGSL không có Mesa driver; không thay kernel |
| M2 GPU runtime (EGL/GLES) | **PARTIAL** - softpipe dev, chưa xác nhận trên máy |
| M3 Render backend | **PARTIAL** - `vqg_gles` cho VQE; QEAF backend có sẵn |
| M4 2D acceleration | **BLOCKED** - phụ thuộc M2 |
| M5 Game optimization | **CAN DO ON HOST** - tối ưu CPU/loop có thể làm và đo trên host |
| M6 3D acceleration | **BLOCKED** |
| M7 LinuxViolet integration | **PARTIAL** - loader + Mesa đã đóng vào initramfs |
| M8 Benchmark | **NOT STARTED** - cần thiết bị |
| M9 Release v1.0 | **NOT STARTED** |

## 7. Việc có thể làm ngay trên host (không cần GPU thật)

- Hoàn thiện backend GLES của VQE (`tools/vqgraphies/src/vqg_gles.c`) và test
  trên llvmpipe (đã có probe chạy đúng).
- Tối ưu CPU renderer của QEAF Engine (game loop, batching, texture cache,
  tránh copy) - đo trên host bằng `qeaf-run-host` + benchmark phần mềm.
- Viết `qeaf-render-info` / `qeaf-gpu-info` với số liệu thật hoặc `N/A`.
- Viết benchmark suite chạy trên host (x86_64) để có baseline CPU trước khi
  có thiết bị.

Không tuyên bố bất kỳ mục GPU nào đã hoàn thành khi chưa có phép đo trên phần
cứng.

## 8. Host baseline (x86_64) - đo thật

Vì chưa có GPU userspace trên thiết bị, baseline CPU được đo trên **host
x86_64** bằng `tools/gpu/bench_qeaf.c`: dùng chính các header rasterizer
QEAF (`qeaf_game.h`, `qeaf_game3d.h`) với mock ABI v6 blit vào backbuffer
720×1560. **Đây không phải số đo của Redmi Note 7 Pro**; chỉ dùng để so sánh
tương đối trước/sau tối ưu.

Lệnh: `bash tools/gpu/build_probe.sh` (gcc -O2, 60 frame/workload).

| Workload | avg | FPS avg | best | p99 | FPS 1% low |
|---|---|---|---|---|---|
| clear toàn màn hình | 0,065 ms | 15.433 | 0,059 ms | 0,142 ms | 7.042 |
| 500 tam giác depth-tested | 42,231 ms | 23,7 | 38,870 ms | 60,582 ms | 16,5 |
| 150 tam giác anti-alias | 80,531 ms | 12,4 | 68,716 ms | 103,767 ms | 9,6 |
| 200 lần vẽ text | 0,410 ms | 2.437 | 0,249 ms | 0,987 ms | 1.013 |
| 100 blit 64×64 | 0,430 ms | 2.326 | 0,287 ms | 0,659 ms | 1.518 |
| g3_present | 0,819 ms | 1.221 | 0,770 ms | 0,899 ms | 1.113 |

Kết luận từ số đo: **nút thắt là rasterizer 3D (fill_triangle / AA)**, chậm
hơn nhiều bậc so với clear/blit/text. Đây chính là phần cần GPU (hoặc tối ưu
inner loop) trong các milestone sau.

## 9. GPU Lab - lần đo đầu (2026-12-22)

Đọc từ `/opt/state/debug/qeaf_perf.log` sau khi chạy GPU Lab (ABI v10) trên máy:

| Metric | avg | p95 |
|---|---|---|
| `qeaf-run on_tick` | 70-82 ms (đỉnh 272 ms) | 71-173 ms |
| `qeaf-run late` | ~580-690 ms | ~1,0-1,1 s |
| `qeaf_host present` (khi có mẫu) | 133 ms | 133 ms |
| `qeaf_host scale` | 93,9 ms | - |
| `qeaf_host status` | 4,7 ms | - |
| `nova-ui vblank` | 31,0 ms | - |
| `nova-ui rot_copy` | không có mẫu (không xoay trong mẫu đó) | - |

Kết luận tạm thời:

- **`on_tick` (rasterizer 3D chạy trong app, CPU) là nút thắt chính** - 70-80 ms mỗi frame cho 400 tam giác + 100 AA.
- Khi present xảy ra, **`scale` (93,9 ms) đã vượt `rot_copy`** trong mẫu này → tối ưu tiếp theo là `scale` (bảng sx tính sẵn + fast path 1:1 + NEON).
- `late` ~600 ms cho thấy vòng lặp trễ xa deadline 16 ms; cần lịch theo deadline sau khi giảm chi phí.

Hạn chế của số liệu: file perf không gắn nhãn phase (2D/3D/blit) và có mẫu nhiễu khi app bị SIGSTOP trong handoff (một mẫu `period` 60,6 s). Cần chạy riêng từng pha để có bảng sạch.

## 10. Sau tối ưu - so sánh trước/sau (2026-12-22)

Tối ưu đã áp dụng trong cây: `rot_copy` transpose theo khối; `scale` dùng bảng map
tính sẵn + fast path 1:1 + NEON RGB565→XRGB8888; status bar cache 1 Hz;
`present_clear_borders` chỉ xoá viền.

| Metric (µs) | Trước | Sau | Cải thiện |
|---|---|---|---|
| `rot_copy` | ~355.000 | **~35.000** | **10×** |
| `scale` | ~36.600 | **~18.300** | **2×** |
| `status` | ~3.850 | **~1.100** | 3,5× |
| `clear` | ~1.016 | **~0,4** | ~2500× |
| `qeaf_host present` | ~414.000 | **~60.000** | 7× |
| `vblank` | ~15.000 | ~5.200 | 3× |
| **Chu kỳ khung** | **~433.000 (2,3 FPS)** | **~66.700 (≈15 FPS)** | **6,5×** |
| `late` | ~600.000 | ~50.000 | 12× |

Kết luận: đã vượt xa baseline nhưng **chưa đạt mục tiêu 58 FPS** (16,7 ms).
Hai chi phí lớn nhất còn lại là `rot_copy` (~35 ms) và `scale` (~18 ms);
bước tiếp theo là NEON cho `rot_copy` và tối ưu bước gather của `scale`.



