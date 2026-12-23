# QEAF WSI ra DRM - thiết kế

Trạng thái: thiết kế. Nối tiếp `QEAF_GPU_HELPER_DESIGN.md` (đã có GPU job
offscreen qua API v12).

## Mục tiêu

Đưa frame do GPU render ra panel của Redmi Note 7 Pro (DRM/KMS SDE + DSI) do
`qeaf-run` sở hữu trong lúc app chạy, không xé hình, có đồng bộ vblank, và giữ
CPU renderer làm fallback.

## Hai lựa chọn

| Cách | Mô tả | Vấn đề |
|---|---|---|
| A. `VK_KHR_display` | Helper tự mở DRM, chọn display/plane qua Vulkan | Tranh chấp DRM master với `qeaf-run` (đang sở hữu display) → không dùng |
| **B. dma-buf + runtime page flip** | Helper render vào image có thể export dma-buf; runtime import vào DRM và flip | Cần truyền fd và đồng bộ buffer - chọn cách này |

## Kiến trúc B

```
qeaf app
  └─ API v12 present(surface)
       └─ qeaf-run (giữ /dev/dri/card0)
            ├─ gửi PRESENT <w> <h> tới helper
            ├─ nhận dma-buf fd qua SCM_RIGHTS
            ├─ drmPrimeFDToHandle + drmModeAddFB2
            ├─ drmModePageFlip(fb)  (đợi flip event/vblank)
            └─ gửi DONE <seq> để helper tái sử dụng buffer
                 └─ qeaf-gpu-helper
                      ├─ VkImage (dma-buf export)
                      ├─ render (Turnip/KGSL)
                      └─ vkGetMemoryFdKHR -> gửi fd
```

- **Truyền fd**: đổi IPC từ `pipe` sang `socketpair(AF_UNIX, SOCK_SEQPACKET)`
  để dùng `SCM_RIGHTS`.
- **Buffer**: double/triple buffering; helper giữ một hàng đợi image và chỉ
  render lại buffer khi nhận `DONE`.
- **Đồng bộ**: page flip event của DRM (hoặc `DRM_IOCTL_WAIT_VBLANK`) là
  nguồn nhịp; app nhận fence qua API.
- **Fallback**: nếu Turnip/helper/WSI lỗi, `qeaf-run` dùng đường CPU present
  hiện có (rot_copy/scale).

## API v12 (mở rộng)

Giữ nguyên hai hàm hiện có, thêm (v13 hoặc mở rộng struct v12 - cần versioning
mới vì ABI đóng băng prefix):

```c
int (*gpu_present_begin)(uint32_t width, uint32_t height, uint32_t *out_surface);
int (*gpu_present_submit)(uint32_t surface, uint32_t *out_seq);
int (*gpu_present_wait)(uint32_t seq, uint32_t timeout_ms);
void (*gpu_present_end)(uint32_t surface);
```

## Milestone

| # | Việc | Điều kiện xong |
|---|---|---|
| W0 | Tài liệu thiết kế (file này) | XONG |
| W1 | Đổi IPC sang socketpair + SCM_RIGHTS; helper export dma-buf một image tĩnh | Runtime nhận được fd hợp lệ trên máy |
| W2 | Runtime import dma-buf → DRM fb → page flip, hiện một màu test | Màn hình hiện màu do GPU render |
| W3 | Swapchain nhiều buffer + fence hai chiều | Không xé hình, không deadlock |
| W4 | API v13 present + app test hiển thị frame GPU | `nova-gpu-present-test` pass trên máy |
| W5 | Backend GPU cho VQEAFEngine dùng chung đường này | Game 2D chạy qua GPU có benchmark |

## Rủi ro

- KGSL/turnip trong helper và DRM trong runtime cùng truy cập GPU - cần thứ
  tự page flip rõ ràng.
- dma-buf cache coherency giữa GPU và display.
- Nếu page flip liên tục khi app chậm: hạ xuống một buffer và chấp nhận FPS
  thấp thay vì blocking.

## Ghi chú

Mọi thành phần giữ nguyên không dùng Alpine: helper dynamic musl, runtime
static musl, DRM driver của kernel Qualcomm hiện có.
