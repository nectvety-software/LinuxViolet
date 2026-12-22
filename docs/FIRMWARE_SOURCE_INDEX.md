# FIRMWARE / DRIVER SOURCE INDEX — violet

Ngày lập: 2026-12-16. Mọi nguồn dưới đây đã được mở/kiểm tra qua web trong
đợt audit này. Trường không xác minh được ghi **UNKNOWN** — tuyệt đối không
đoán commit SHA, nhánh hay nội dung.

Quy ước: `Repo` = URL; `Tổ chức`; `Nhánh`; `Commit SHA`; `Kernel`; `Thiết bị
mục tiêu`; `SoC tương thích`; `Firmware đi kèm`; `License`; `Dependency`;
`Khả năng port`; `Thay đổi cần`.

## 1. Qualcomm downstream / LineageOS

### 1.1 Kernel SM6150 (nguồn kernel chính của NovaLinux)

- Repo: https://github.com/LineageOS/android_kernel_xiaomi_sm6150
- Tổ chức: LineageOS. Nhánh mặc định: `lineage-24.0` (kiểm 2026-12-16).
- Commit SHA: **UNKNOWN** (cần ghim khi port; repo local đang dùng
  `/root/lineageos-src/kernel/xiaomi/sm6150`).
- Kernel: `4.14.357-openela` (Makefile). Thiết bị mục tiêu: violet.
- SoC tương thích: SM6150/Snapdragon 675.
- Firmware đi kèm: **không** (firmware trích từ phân vùng thiết bị).
- License: GPL-2.0.
- Dependency: toolchain aarch64, vendor blobs cho userspace Android.
- Khả năng port: **VERIFIED** (đang là kernel chạy trên máy).
- Thay đổi cần: port `btqca`/`hci_qca` WCN3990 từ mainline; thêm GPIO reset
  BT; hoàn thiện machine driver audio; (tuỳ chọn) CAMSS.

### 1.2 Device tree + vendor blobs violet

- Repo: https://github.com/LineageOS/android_device_xiaomi_violet
  (nhánh mặc định `lineage-23.2`) và
  https://github.com/LineageOS/android_device_xiaomi_sm6150-common
  (nhánh `lineage-24.0`).
- Commit SHA: **UNKNOWN**.
- Thiết bị: violet. SoC: SM6150. License: Apache-2.0 cho device tree;
  blobs độc quyền Qualcomm/Xiaomi.
- Firmware/HAL đi kèm: sensor SSC HAL (`sensors.ssc.so`, `libssc.so`), camera
  sensor blobs (`imx586`, `ov12a10`, `s5k5e8`, …), fingerprint HAL FPC/Goodix.
- Khả năng port: **THẤP cho blobs** (Android HAL, không chạy trên musl native);
  **CAO cho thông tin phần cứng** (tên sensor, module).
- Thay đổi cần: chỉ tham khảo cấu hình; không đưa Android HAL vào OS.

### 1.3 Kernel SM6150 khác (đối chiếu)

- Repo: https://github.com/GuaiYiHu/android_kernel_xiaomi_sm6150
- Commit SHA/nhánh: **UNKNOWN** (chưa mở trong đợt này).
- SoC: SM6150. License: GPL-2.0. Khả năng port: **UNKNOWN** cho tới khi so.

## 2. Mainline Linux

### 2.1 SoC SM6150/QCS615 (`talos`)

- Repo: https://github.com/torvalds/linux
- File: `arch/arm64/boot/dts/qcom/talos.dtsi`, `qcs615-ride.dts`.
- Tổ chức: Linux Foundation/torvalds. Nhánh: master. Commit SHA: **UNKNOWN**.
- Kernel: mainline hiện hành. Thiết bị đích của file: QCS615 EVK.
- SoC tương thích: SM6150/QCS615 (cùng dòng). Firmware: không.
- License: GPL-2.0. Dependency: devicetree, clk, pinctrl upstream.
- Khả năng port: **TRUNG BÌNH** (EVK-shaped; không có WCN3990/modem/IPA).
- Thay đổi cần: viết DTS violet riêng, thêm WCN3990, không thể dùng nguyên.

### 2.2 Bluetooth WCN3990 (`btqca`, `hci_qca`)

- Repo: https://github.com/torvalds/linux →
  `drivers/bluetooth/btqca.c`, `drivers/bluetooth/hci_qca.c`.
- Nhánh master; SHA **UNKNOWN**; kernel mainline.
- Thiết bị đích ban đầu: nhiều máy Qualcomm dùng WCN3990; SoC tương thích:
  cùng chip WCN3990.
- Firmware đi kèm: tên `qca/crbtfw21.tlv` + `qca/crnv21.bin` (theo driver/log
  LKML https://lists.openwall.net/linux-kernel/2019/07/06/74).
- License: GPL-2.0. Dependency: serdev, tty, hci core.
- Khả năng port: **CAO** về phần cứng (đúng chip), **TRUNG BÌNH** về API vì
  cần backport sang 4.14. Tham chiếu lịch sử:
  https://lwn.net/Articles/761628.
- Thay đổi cần: backport logic TLV download, baudrate switch, reset; áp
  `kernel/qca-bt-init-speed.patch` hoặc thay bằng logic mainline; thêm GPIO.

### 2.2b Bluetooth CAF 4.14 hiện tại

- Repo: LineageOS sm6150 (mục 1.1), `drivers/bluetooth/btqca.c`, `hci_qca.c`.
- Đã kiểm: **không chứa chuỗi/handling WCN3990** (chỉ code ROME cũ
  `qca_uart_setup_rome`, `rome_tlv_*`).
- Khả năng port: **KHÔNG ĐỦ** một mình → phải backport từ 2.2.

### 2.3 GPU Adreno 612 (Mesa Turnip KGSL + Zink + Vulkan loader)

- Mesa 26.3.2 (`https://archive.mesa3d.org`): Turnip có backend **KGSL**
  (`src/freedreno/vulkan/tu_knl_kgsl.cc`) dùng `/dev/kgsl-3d0`, không cần
  `drm/msm` GPU. Gallium freedreno không hỗ trợ KGSL -> OpenGL ES qua
  **Zink + Turnip**. License MIT.
- Vulkan-Loader/Headers tag `vulkan-sdk-1.4.363.0` (Khronos, Apache-2.0);
  ICD `freedreno_icd.aarch64.json` trỏ `libvulkan_freedreno.so`.
- libdrm 2.4.134 (self-built musl) cho DRI screen probe của EGL surfaceless;
  zlib 1.3.1 tĩnh PIC; đã build và kiểm tra trên máy thật 2026-12-22.
- Firmware bắt buộc từ `vendor.img` **LineageOS 23.2**: `a630_sqe.fw` 32136 B
  sha256 `36298bd5...`, `a612_zap.elf` `ed92b6f1...`, `a612_rgmu.bin`
  `5021c4d0...`, `a612_zap.b00/.b01/.b02/.mdt`. Firmware MIUI cũ (`a630_sqe.fw`
  31792 B `a1562943...`, `a612_zap.elf` `a96583ca...`) gây CP page fault.
- Chi tiết build/tích hợp: `docs/GPU_ACCELERATION_AARCH64.md`; kết quả:
  `docs/GPU_ACCELERATION_AUDIT.md`.

### 2.4 Camera CAMSS SM6150

- Repo: https://github.com/torvalds/linux →
  `drivers/media/platform/qcom/camss/` (có `qcom,sm6150-camss`).
- SHA **UNKNOWN**; license GPL-2.0.
- SoC tương thích: SM6150. Thiết bị đích: QCS615 EVK.
- Khả năng port: **TRUNG BÌNH cho RAW/RDI**, **THẤP cho ISP đầy đủ**
  (không AF/AWB/3A). Dependency: media controller, CSIPHY/CSID/VFE.
- Thay đổi cần: DTS CCI + sensor (IMX586), libcamera pipeline handler
  (chỉ có bản đề xuất 2019, chưa chốt).

### 2.5 Audio codecs

- WCD937x: https://github.com/torvalds/linux → `sound/soc/codecs/wcd937x.c`
  (commit đầu 2024-05-24 theo git log, SHA **UNKNOWN**), GPL-2.0.
- TAS2563: hỗ trợ qua driver mainline `tas2781` (binding `tas2562` cũ đã bỏ).
- Machine driver SM6150: **không có** upstream trong `sound/soc/qcom`.
- Khả năng port: **TRUNG BÌNH** (codec có, machine driver phải viết/port).
- Thay đổi: port machine driver + routing MI2S/WCD937x/TAS2563, ACDB.

## 3. Userspace / hệ thống

### 3.1 ModemManager (telephony)

- Repo: https://gitlab.freedesktop.org/mobile-broadband/ModemManager
- Tổ chức: freedesktop/ModemManager. Nhánh: main (phiên bản khi audit
  **UNKNOWN**, nhưng NEWS ghi Voice interface từ **1.18.0**).
- Kernel: dùng QMI/QRTR của kernel 4.14 (không phụ thuộc driver mới).
- Thiết bị: mọi modem QMI; SoC tương thích: SM6150 modem X12 (nguyên tắc).
- Firmware: không. License: LGPL-2.1.
- Dependency: glib, libqmi, libqrtr, qrtr-ns, pd-mapper, rmtfs.
- Khả năng port: **CAO** (đúng chuẩn QMI). Rủi ro: voice/VoLTE, firmware mcfg.
- Thay đổi: đóng gói vào rootfs, cấu hình APN, test SIM.

### 3.2 QRTR stack

- `qrtr-ns`, `rmtfs`, `pd-mapper` hiện có trong rootfs/modem path. Nguồn
  package: pmaports (https://gitlab.com/postmarketOS/pmaports), nhánh/SHA
  **UNKNOWN**. License: BSD/GPL tuỳ công cụ. Khả năng port: **VERIFIED**
  (đang chạy trên máy).

### 3.3 GNSS qua QMI LOC

- Bằng chứng thiết bị khác:
  https://raw.githubusercontent.com/Sr-0w/hotdog-linux-bringup/main/docs/evidence/2026-08-10-gnss-qmi-loc.md
- Khả năng port: **TRUNG BÌNH** (modem GNSS có thể mở qua QMI LOC sau
  `pd-mapper`); cầu userspace (gnss-share) hỗ trợ chưa chắc.
- Thay đổi: bật `CONFIG_GNSS` khi có driver phù hợp hoặc dùng QMI LOC trực tiếp.

### 3.4 postmarketOS violet (trạng thái tham khảo)

- Trang: https://wiki.postmarketos.org/wiki/Xiaomi_Redmi_Note_7_Pro_(xiaomi-violet)
- Kết quả kiểm: “This device is marked as not booting”; Mainline: **no**.
- Không tìm thấy package `device-xiaomi-violet` công khai trong đợt kiểm.
- Khả năng port: **THẤP/UNKNOWN** (chưa có port chạy được để tham chiếu).

## 4. Firmware trên thiết bị

| Nhóm | Nguồn | License | Ghi chú |
|---|---|---|---|
| WLAN `wlanmdsp.mbn`, `bdwlan.*` | dump stock / phân vùng modem của chính máy | Qualcomm độc quyền | Xem `FIRMWARE_INVENTORY.md` §1 |
| ADSP `adsp.mdt/b*` | stock dump hoặc `/modem` | Qualcomm độc quyền | Hai nguồn hash khác nhau |
| Modem `modem.mdt/b*` | `/modem` (p82) | Qualcomm độc quyền | Không tái phân phối |
| BT `crbtfw21.tlv`, `crnv21.bin` | `/btfw` (p38) | Qualcomm độc quyền | Hash ở `FIRMWARE_INVENTORY.md` §4 |
| TAS2563 `tas2563_uCDSP.bin` | repo (28.871 B, sha 84e067e4…) | **UNKNOWN** (nhà sản xuất TI) | Chỉ dùng cho thiết bị cá nhân |

**Quy tắc:** không tải firmware từ site không rõ nguồn; mọi blob phải có
đường dẫn nguồn + SHA-256; không đưa blob Qualcomm vào bản phát hành công khai.
