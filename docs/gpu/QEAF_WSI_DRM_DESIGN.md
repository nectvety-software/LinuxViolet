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

## Tiến độ triển khai (2026-12-24)

### W1 (xong) — socketpair + SCM_RIGHTS + dma-buf export
- `qeaf_gpu_ipc.c`: `socketpair(AF_UNIX, SOCK_SEQPACKET)`, `qeaf_gpu_ipc_request_fd()` nhận dma-buf fd qua `SCM_RIGHTS`.
  - **Sửa lỗi IPC**: `read_line()` cũ đọc từng byte trên `SOCK_SEQPACKET` → mỗi `read(1)` vứt phần còn lại của datagram, làm `INFO`/`FILL`/`FILL_EXPORT` trả rác. Đổi thành một `recv()` đọc trọn datagram rồi cắt tại `\n`.
- `qeaf_gpu_helper.c`: lệnh `BUFFER <size>` (`VK_KHR_external_memory_fd` + `vkGetMemoryFdKHR`, trả fd qua `sendmsg`), `FILL_EXPORT <pattern>` (`vkCmdFillBuffer` lên buffer export + fence), `RELEASE`.

### W2 (xong) — runtime import dma-buf → DRM fb → page flip
- `nova-ui.c` / `nova-ui.h`: `nv_flip_dmabuf(fd, w, h, pitch)` dùng `DRM_IOCTL_PRIME_FD_TO_HANDLE` → `DRM_IOCTL_MODE_ADDFB2` (XRGB8888) → `page_flip()` → `wait_vblank()` → `DRM_IOCTL_MODE_GETCRTC` xác nhận CRTC đang quét đúng `fb_id`; giải phóng fb/handle cũ ở lần gọi sau và trong `nv_ui_release()`. `nv_wsi_fb_id()` trả fb id hiện tại.
- `qeaf-run.c`: `wsi_test_run()` (opt-in qua `/opt/state/wsi_test`, tiêu cờ khi dùng) gọi `BUFFER 1080*2340*4`, 3 lần `FILL_EXPORT` + `nv_flip_dmabuf()`, ghi `DONE <seq>` + `wsi_fb`/`crtc_fb`/`match` vào `/opt/state/debug/wsi.log`, rồi `RELEASE` + `qeaf_gpu_ipc_shutdown()`. **Không** đổi đường CPU present mặc định.
- Bằng chứng trên máy thật (sau reboot từ `boot-wsi.img`):
  ```
  START pw=1080 ph=2340
  BUFFER rc=0 fd=11 size=10108928
  seq=1 fill=ok(OK) flip=0 wsi_fb=189 crtc_fb=189 match=1 DONE 1
  seq=2 fill=ok(OK) flip=0 wsi_fb=191 crtc_fb=191 match=1 DONE 2
  seq=3 fill=ok(OK) flip=0 wsi_fb=193 crtc_fb=193 match=1 DONE 3
  END
  ```
  `INFO` → `OK 20803 4206955 109064194 Turnip Adreno (TM) 612`; `FILL 4096 0xdeadbeef` → `0xdeadbeef`. `qeaf-run` vẫn sống, pin 100%, Bluetooth `powered=true`.

### Chưa làm (W3–W5)
- **W3**: swapchain nhiều buffer + fence hai chiều (hiện `nv_flip_dmabuf` giữ 1 fb imported tại một thời điểm; đủ cho smoke test, chưa tối ưu double/triple buffering).
- **W4**: API v13 `gpu_present_begin/submit/wait/end` + `nova-gpu-present-test` (hiện chỉ có smoke test nội bộ `wsi_test_run`, chưa mở rộng ABI v13).
- **W5**: backend GPU cho VQEAFEngine dùng chung đường này, giữ CPU renderer làm fallback.

### Build / flash
- `tools/qeaf/qeaf-gpu-helper` `72784 B` sha256 `52b5ec2453bf53d49bf12b63ee9b3a75a05b11050d58234ab43ae63a62ac287b` (dynamic musl, dlopen Turnip).
- `tools/qeaf/qeaf-run` `1207272 B` sha256 `120837e63621a89694427bb1396d31455194f68c6dc648e5e0d130e8a2035c9d` (static musl, `QEAF_HAVE_VULKAN=1`).
- `out/native/initramfs-wsi.cpio.lzma` sha256 `eb37fd49d8b3c59ad930a829277db9b5d86ac788c5f04e3be621b499461d8cca` (489 entries = 488 + `usr/bin/qeaf-gpu-helper`, chỉ `qeaf-run` đổi; mọi entry khác byte-identical).
- `out/boot-wsi.img` `49262592 B` sha256 `d9751b8e9c30189fd4bdc864c1ee18f200f0171a94314a95fe49ffea67185c51` — **FLASHED & VERIFIED** (`/dev/mmcblk0p76`, kernel/dtb/cmdline giữ nguyên).
