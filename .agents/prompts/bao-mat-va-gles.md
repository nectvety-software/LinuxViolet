# Prompt — Vân tay, Kho bảo mật và OpenGL ES/EGL (GLES) trên violet

Bạn là AI agent đang làm việc trên NovaLinux/LinuxViolet tại
`D:\os-system\LinuxViolet`. Prompt này tóm tắt **luật bắt buộc** cho ba mảng
đã bàn giao ngày 2027-01-01: vân tay FPC1020 → Face ID & Mật mã, Kho bảo mật
`nova-vault` (Files/Gallery/Shell), và OpenGL ES/EGL qua Mesa Zink trên
Turnip-KGSL. Tài liệu chi tiết: `docs/fingerprint.md`, `docs/face-id.md`,
`docs/SECURITY_DESIGN.md` §1.6, `docs/GPU_CPU_AUDIT_2026-12-31.md` §6,
`docs/GPU_ACCELERATION_AUDIT.md`, `docs/GPU_ACCELERATION_AARCH64.md`.

## 1. Vân tay (`tools/fingerprint/`, `nova-fingerprint`)

- **Một tiến trình duy nhất được giữ cảm biến.** `nova-fingerprint` (daemon,
  `/usr/bin/nova-fptouch` là symlink → `nova-fingerprint`, init chạy
  `nova-fptouch 30`) mở `/dev/qseecom`, `/dev/ion`, node `irq` và phục vụ
  `STATUS/ENROLL/VERIFY/LIST/REMOVE` trên `/tmp/nova-fpd.sock` (0600).
  Không được chạy hai daemon cùng lúc (2 fd qseecom → 2 app `fpctzapp` cùng
  giành IRQ; sau mỗi lần reboot native `/usr/bin` có thể revert về binary
  `nova-fptouch` cũ → phải `ln -sf nova-fingerprint /usr/bin/nova-fptouch`
  trước khi chạy provider).
- **Sau mỗi lệnh TA phải đọc `/sys/bus/platform/devices/soc:fpc1020/irq`**
  (`sysfs_notify` latch); TA chỉ nhận lệnh sau `(10,0)`; khi ngón tay giữ, IRQ
  bắn mỗi khung (~23 fps) nên phải đi qua pha UP `(10,2)`/`(10,1)==1`; vòng
  chờ verify/enroll phải poll cả socket (client ngắt → cancel) lẫn IRQ với
  deadline.
- Giao thức TA đầy đủ (group 3/4/10/11) ở `docs/fingerprint.md` §4–§5. Không
  có keymaster/gatekeeper trong image → HAT token không dùng được; chỉ dùng
  `(3,6)=0` (tắt kiểm token, fallback challenge + token rỗng).
- DB template `/opt/state/fingerprint/db.bin` (0600, atomic tmp+rename; env
  `FPTOUCH_DB`, thư mục theo `NOVA_FACEID_DIR`); `enroll` phát
  `STEP <remaining> <status>` (CLI ghi `--progress FILE`), `verify` trả
  0 khớp / 1 không khớp / 2 lỗi provider / 3 timeout-hoặc-huỷ.
- Ghép với shell qua `screens_faceid.c` (2 slot job: camera `fid_job` + vân tay
  `fp_job`; `vq_faceid_enrolled()` = Face ID **hoặc** vân tay;
  `vq_faceid_face_enrolled()` chỉ Face ID). Vân tay **không** mở khoá được
  Kho bảo mật đang khoá (chỉ PIN mới giải mã được master key).
- Kiểm thử: `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` phải in
  `FACEID_HOST_TEST_PASS fails=0`; trên máy `nova-fingerprint status` →
  `READY enrolled=N`, `nova-fingerprint list`, `remove all`. Chưa có nghiệm thu
  ngón tay thật (enrolled=0) tính đến 2027-01-01.

## 2. Kho bảo mật (`tools/vault/vault.c`, `nova-vault`)

- **Mã hoá tự viết, không OpenSSL**: ChaCha20-Poly1305 (RFC 8439), SHA-256,
  HMAC-SHA256, HKDF-SHA256, PBKDF2-HMAC-SHA256 200 000 vòng. Mọi thay đổi
  `vault.c` phải chạy `out/vault/nova-vault selftest` → `VAULT_SELFTEST_PASS
  fails=0` (vector RFC §2.3.2/2.4.2/2.5.2/2.8.2 + roundtrip + ảnh thu nhỏ).
  Định dạng/không tương thích: đổi magic (`NOVAKEY1`/`NOVAIDX1`/`NOVAENC1`)
  nếu đổi layout, đừng sửa lặng lẽ.
- **Mô hình khoá**: mật mã = PIN màn hình; master 32 B bọc trong `key.nvk`
  bằng KEK = PBKDF2(PIN, salt 16 B, 200k), AAD = 40 B đầu phong bì. `changepin`
  bọc lại bằng salt/nonce mới. Khi mở: `/run/nova-vault/key` (tmpfs, 0600) +
  bản giải mã tạm `/run/nova-vault/tmp/`; `lock` xoá cả hai. Không ai khác
  được ghi khoá/định dạng kho nếu không cập nhật `docs/SECURITY_DESIGN.md`.
- **Shell** (`screens_faceid.c`): `vq_pin_ok_hook(pin)` gọi `nova-vault unlock`
  nền sau **mọi** lần PIN đúng; đổi PIN → `changepin` nền; mọi đường vào
  `S_LOCK` gọi `vq_vault_lock_on_lock()` (`nova-vault lock`); mục `KHO BẢO MẬT`
  (Tạo/Khoá/Dỡ; `Dỡ` chỉ khi kho rỗng + đang mở + xác minh PIN); chặn gỡ PIN
  khi kho còn mục.
- **Files/Gallery** chỉ gọi CLI qua `fork/exec` argv (không shell), PIN qua
  stdin (không argv/file). Cổng vào kho: `nova-fingerprint verify --timeout
  15000` nếu đã đăng ký; thất bại quay về PIN (Files) / báo lỗi Gallery; kho
  LOCKED chỉ mở bằng PIN (`vault status` exit 4/3/0 = INIT/LOCKED/UNLOCKED).
  Ảnh thu nhỏ `.nvt` là plaintext thô (không đầu tên/mime) — `obj_open` có nhánh
  `thumb` xử lý riêng; `extract` không xoá mục, `add` xoá tệp gốc, `open` ghi
  bản giải mã vào `/run/nova-vault/tmp/<tên>`.
- Kiểm thử bắt buộc sau mọi sửa đổi vault/shell/apps:
  - `out/vault/nova-vault selftest` → `VAULT_SELFTEST_PASS fails=0`
  - `NOVA_PREVIEW_TEST=1 ./out/files-preview-bin` → `SELECT_TEST: 27/27`,
    `VAULT_TEST: 56/56`
  - `NOVA_PREVIEW_TEST=1 ./out/gallery-preview-bin` → `GALLERY_VAULT_TEST: 24/24`
  - `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` → `FACEID_HOST_TEST_PASS fails=0`
- Giới hạn phải nói rõ khi tài liệu hoá: mọi tiến trình chạy root nên đọc
  được `/run/nova-vault/key` khi kho đang mở; PIN 4 số ⇒ brute-force chỉ bị
  PBKDF2 làm chậm; vân tay chỉ là cổng UI phụ; template vân tay lưu
  `/opt/state/fingerprint/db.bin` không có TEE bảo vệ thêm; chưa có audit log.

## 3. OpenGL ES / EGL qua Zink + Turnip-KGSL (`tools/vqgraphies/src/vqg_gles.*`)

- **Không dùng gallium `freedreno`** (cần `drm/msm` GPU — kernel 4.14 chỉ có
  KGSL). GLES/EGL đi qua **Mesa Zink** trên **Turnip-KGSL**: EGL 1.5,
  `OpenGL ES 3.2 Mesa 26.3.2`, `GL_RENDERER=zink Vulkan 1.3(Turnip Adreno (TM)
  612 (MESA_TURNIP))`. Chỉ cần `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/
  freedreno_icd.aarch64.json` (init đã export); không cần `EGL_PLATFORM` hay
  `GALLIUM_DRIVER`.
- **Khi chạy probe phải đặt `VQG_BACKEND=gles`** — không đặt thì backend mặc
  định là CPU và `gles_frame_test` in `backend=cpu blit_rc=-1 fallback=OK`
  (fallback CPU, không phải lỗi EGL). Đó là lý do bảng trạng thái cũ ghi sai
  "GLES/EGL BLOCKED".
- **UI mặc định vẫn CPU**: đo trên máy 21–24 FPS (Zink + `glReadPixels`) so
  với 69 FPS CPU ở 720×1560. Đừng đổi mặc định sang GPU nếu không có phép đo
  mới; muốn nhanh hơn cần trình bày dma-buf→KMS (hoặc `VK_KHR_display`) thay
  readback.
- **Build**: engine `tools/vqgraphies/engine/vqe_*.c` include `"vqg_gles.h"` từ
  `tools/vqgraphies/src` → mọi lệnh biên dịch engine phải có
  `-I tools/vqgraphies/src` (đã thêm vào `tools/shell/preview.sh`,
  `tools/build-vqg.sh`, `tools/build-ui.sh`, `build/make_rootfs.sh`,
  `tmp/build-shell-arm64.sh`). Build tĩnh glibc (shell/apps) biên dịch
  `vqg_gles.c` thành stub → CPU như cũ; GPU chỉ bật ở bản musl-dynamic biên
  dịch `-DVQG_ENABLE_GLES` (probe `tools/gpu/build_vqg_gles.sh`) hoặc app
  `-DNOVA_UI_GLES` (`vqg_gles_blit_frame()` trong `nv_present()`).
- `build/make_rootfs.sh` khối GPU build + cài `vqg_gles_test`,
  `gles_frame_test`, `egl_info` vào `/usr/bin` khi có `/root/build/mesa/
  gl-include` + `/root/zig/zig`; `tools/gpu/build_vqg_gles.sh` tự fallback
  lib staged `/root/build/gpu-stage/usr/lib` nếu thiếu `out/gpu/mesa-a64`.
  `tools/gpu/egl_info.c` là probe từng bước (`STAGES=1..5`, `EGL_PLATFORM=
  surfaceless|device|default`).
- **Cảnh báo vận hành**: đã gặp điện thoại mất ping/SSH/COM5 sau khi chạy các
  probe Zink (2027-01-01, chưa rõ nguyên nhân); theo dõi
  `dmesg | grep -i -E "kgsl|fault|Power-off reason"` khi máy lên lại; nếu tái
  diễn thì không bật `VQG_BACKEND=gles` trên máy thật.

## 4. Quy ước chung khi sửa ba mảng trên

- Mọi thay đổi lớn: đọc `CHANGELOG/README.md` + entry liên quan, ghi entry mới
  ở cuối `CHANGELOG/YYYY-MM-DD.md` (UTC+7), cập nhật `CHANGELOG.md` (bảng
  trạng thái) và `docs/` liên quan; chỉ commit/push khi người dùng yêu cầu.
- Không flash khi chưa được phép; quy trình flash + giới hạn kích thước boot
  (~49 MB) ở `.agents/nap-rom-recovery.md`.
- Sau mỗi lần `make_rootfs.sh`/`build_boot.sh` nhớ chép ảnh sang `out/` và ghi
  hash; sau flash kiểm `sha256sum /usr/bin/nova-*`, `nova-fingerprint status`,
  `nova-vault status`.
