# GPU Acceleration - audit Adreno 612 trên NovaLinux

Ngày: 2026-12-21. Thiết bị: Redmi Note 7 Pro (`violet`), SM6150, Adreno 612
(a6xx), kernel Linux 4.14 (vendor Qualcomm).

Kết luận nhanh: **không thể có GPU acceleration userspace (Mesa/Freedreno/
Turnip) trên kernel hiện tại**, vì kernel dùng **KGSL** của Qualcomm chứ
không phải `drm/msm` GPU mà Mesa yêu cầu. Không port kernel driver trong dự án
này. Giữ CPU renderer và chỉ thêm phần đo lường GPU.

## 1. Hiện trạng (đo từ kernel config và rootfs thật)

| Thành phần | Trạng thái | Bằng chứng |
|---|---|---|
| KGSL (Adreno downstream) | Có | `CONFIG_QCOM_KGSL=y`, `CONFIG_QCOM_KGSL_IOMMU=y`, `/dev/kgsl-3d0` trên máy |
| DRM/MSM | Có (chỉ display) | `CONFIG_DRM_MSM=y`, `CONFIG_DRM_MSM_DSI_STAGING=y`; shell vẽ qua DRM |
| GPU model | Adreno 612 | `hw` console: `gpu: Adreno612v1` |
| kgsl devfreq/thermal | Có node | `/sys/class/kgsl/kgsl-3d0/{gpu_busy_percentage,devfreq,temp}` |
| Mesa / libGLES / libEGL / libvulkan | **Không có** | `find /root/build/rootfs` không thấy thư viện nào |
| Freedreno / Turnip | **Không có** | không có DRI driver/ICD Vulkan trong rootfs |
| Renderer của nova-ui / VQGraphies | **CPU** | VQE blit + Canvas RGB565 |

## 2. Vì sao Mesa không chạy được

- **Freedreno (Mesa OpenGL)** và **Turnip (Vulkan)** giao tiếp với GPU qua
  **`drm/msm` + msm_gpu/a6xx**. Kernel 4.14 của violet dùng **KGSL**
  (`drivers/gpu/msm`), giao diện hoàn toàn khác.
- Mesa từng có backend KGSL rất cũ, đã bị xoá khỏi upstream từ nhiều năm và
  không hỗ trợ a6xx.
- `drm/msm` trong kernel này phục vụ display (DSI/MDP), không expose GPU.
- Không có `libGLESv2_adreno.so`/`libvulkan` của Qualcomm trong ảnh; và các
  blob đó là Android Bionic, không chạy trên musl.

## 3. Các lựa chọn

| Lựa chọn | Khả thi | Đánh giá |
|---|---|---|
| A. Giữ CPU renderer (hiện tại) | **Có** | Ổn định, đã chạy; VQE tối ưu phần mềm |
| B. Port mainline `drm/msm` a6xx vào kernel 4.14 | Rất khó | Là viết/backport kernel driver - ngoài phạm vi quy tắc dự án; nhiều tháng |
| C. Nâng kernel lên mainline (msm a6xx) | Rất khó | Mất driver Qualcomm (DSI, modem, camera, audio…), rủi ro không boot |
| D. Dùng blob Qualcomm Adreno | Không | Bionic-only, proprietary, không có nguồn |
| E. Tận dụng kgsl bằng Mesa fork cũ | Không thực tế | Không hỗ trợ A612 |

## 4. Việc đã làm trong phạm vi cho phép

- Thêm lệnh console native **`gpu`** đọc kgsl sysfs: `gpu_model`,
  `gpu_busy_percentage`, `devfreq/cur_freq`, `max_freq`, `governor`, `temp`,
  `gpubusy` (dùng cho yêu cầu 7 khi có GPU workload thật).
- Giữ nguyên CPU renderer làm fallback duy nhất (yêu cầu 6).
- Không thêm Mesa/Vulkan giả hay blob.

## 5. Lộ trình có cổng (nếu quyết định theo đuổi)

1. Đo baseline CPU: FPS của shell/nova-ui khi cuộn, mở app (đã có màn hình native).
2. Nếu muốn thử nghiệm GPU: dựng **Mesa freedreno trên QEMU/llvmpipe hoặc thiết bị mainline khác** để phát triển backend GLES cho VQE trước - không cần GPU thật.
3. Chỉ khi có quyết định nâng kernel/port `drm/msm` mới tích hợp lên violet.
4. Mỗi bước phải giữ khả năng boot bằng CPU renderer và backup rollback.

## 6. Đo lường trên máy

Console native:

```
gpu
```

in các giá trị kgsl ở trên. Khi `gpu_busy_percentage` > 0 nghĩa là có tải GPU
(từ các app Android-style? hiện không có) - hữu ích để xác nhận GPU thật sự
nhàn khi UI render CPU.

## 7. Rủi ro

- Thay kernel để có GPU sẽ phá toàn bộ driver đang chạy (display, modem,
  camera, audio, touch).
- Blob Android không dùng được với musl và không có nguồn.
- Tài liệu này không tuyên bố GPU acceleration đã hoàn thành; chỉ audit và
  công cụ đo.
