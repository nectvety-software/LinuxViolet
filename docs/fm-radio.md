# Đài FM — WCN3990 (Cherokee), FM-HCI trên UART Bluetooth

Trạng thái 2027-01-02: **driver đã viết + build xong, chưa flash lên máy**
(ảnh boot hiện tại `4e06d4cb…` vẫn chưa có `/dev/radio0`).

## 1. Kiến trúc

Redmi Note 7 Pro (`violet`) dùng combo WCN3990; khối FM nằm trong cùng chip
với Wi-Fi/BT. Không có tuner I²C rời.

- **Điều khiển (control plane):** lệnh FM-HCI trên **cùng UART với Bluetooth**
  (`/dev/ttyHS0`, `hci_qca`):
  - host → chip: `0x11` + `opcode` LE16 + `plen` + `params`
  - chip → host: `0x14` + `evt` + `plen` + `params`
  - opcode = `(OGF << 10) | OCF` (OGF 0x13 RECV, 0x15 COMMON, 0x3F DIAG)
  - khi rảnh > ~100 ms lõi FM ngủ; gửi byte **`0xFD`** (IBS wake) trước khi
    gửi lệnh (lệnh gửi lúc ngủ được xếp hàng và xử lý sau khi đánh thức).
- **Audio:** SLIMbus TX1/TX2 của WCN3990 (`btfm_slim_wcn3990`, ASoC DAI
  `btfm_fm_slim_tx`, backend `LPASS_BE_SLIMBUS_8_TX` = "Slimbus8 Capture"
  `00-34`). Lệnh `ENABLE_SLIMBUS(1)` bật cổng audio trên chip; mixer
  `INTERNAL_FM_RX Audio Mixer MultiMediaX` + capture `MultiMedia1` mở đường
  thu. Audio chưa được nối tự động trong driver (xem §6).

## 2. Chuỗi lệnh đã kiểm chứng trên máy

Thứ tự thực tế (giống `FMRadioService.fmOn()` của Qualcomm):

| Bước | Lệnh | OGF/OCF | opcode | Ghi chú |
|---|---|---|---|---|
| 0 | wake | — | byte `0xFD` | trước mỗi lệnh nếu idle > 50 ms |
| 1 | ENABLE_SLIMBUS(1) | 0x3F/0x0E | 0xFC0E | phải gửi trước ENABLE_RECV |
| 2 | ENABLE_RECV | 0x13/0x01 | 0x4C01 | CC trả `status=0` + `recv_conf` |
| 3 | SET_RECV_CONF | 0x13/0x04 | 0x4C04 | `{0,0,2,0, lo u32, hi u32}` 12 byte |
| 4 | SET_MUTE_MODE | 0x13/0x05 | 0x4C05 | `{hard, soft}` |
| 5 | SET_STEREO_MODE | 0x13/0x06 | 0x4C06 | `{0,1,1,1}` |
| 6 | SET_EVENT_MASK | 0x13/0x16 | 0x4C16 | `0x07` |
| 7 | SET_ANTENNA | 0x13/0x07 | 0x4C07 | `0` |
| 8 | TUNE_STATION | 0x15/0x01 | 0x5401 | u32 kHz LE → CMD_STATUS 0 rồi TUNE_STATUS (evt 0x01) |
| — | DISABLE_RECV | 0x13/0x02 | 0x4C02 | khi đóng |
| — | ENABLE_SLIMBUS(0) | 0x3F/0x0E | 0xFC0E | khi đóng |

Kết quả đo trên máy (probe userspace): mọi lệnh CC `status=0x00`; TUNE 87.5
MHz → `TUNE_STATUS sub=0 freq=87500 serv=0 rssi=-115 stereo=0 rds=0 mute=0
sinr=-5 intf=58` (chưa có đài/anten → RSSI rất thấp; cần cắm tai nghe làm
anten). LƯU Ý: nếu chờ ≥ ~200 ms giữa 2 lệnh, lệnh kế bị lõi FM ngủ bỏ qua cho
tới khi gửi `0xFD`; driver gửi các lệnh nối tiếp ngay sau CC.

## 3. Firmware (patch + NVM)

- `crbtfw21.tlv`: TLV type 1 (PATCH), `patch_ver` 0x0002, `dwnd_cfg` 0x03
  (SKIP_EVT_VSE_CC) — 225.404 B, 928 đoạn 243 B. Chip giữ patch 0x2 qua warm
  reboot; sau cold boot (mất nguồn) về patch 0x1.
- `crnv21.bin`: TLV ngoài type 4 (`TLV_TYPE_BT_FM_NVM`, 4.615 B payload) gồm
  TLV con type 2 (BT NVM, 3.607 B) + type 3 (**FM NVM**, 1.000 B, tag 22…76).
  Khi chip còn patch 0x1, tải NVM bị từ chối ở đoạn cuối (`result=0x05`); sau
  khi tải patch 0x2, tải NVM thành công (20 đoạn, `result=0x00`).
- Sửa NVM trước khi tải: tag 17 `data[0] &= ~0x80` (tắt SIBS), `data[2]=0`
  (baud code 115200); tag 27 `data[0] &= ~0x01` (tắt deep sleep) — giống
  `PatchDLManager` của HAL Android.
- `tools/bt/qca-fwload.c` (chạy trong `init` trước `btattach`): wake+HCI_Reset
  → EDL VER (0xFC00/0x19) → nếu patch khác 0x0002 thì tải patch TLV (928 đoạn,
  22 ms/đoạn) → chờ chip reboot → tải NVM đã sửa (20 đoạn, chờ VSE từng đoạn)
  → wake+HCI_Reset. Kiểm chứng trên máy 2027-01-02 (bản trong initramfs
  `out/boot-novalinux-fm.img`): lần đầu từ patch 0x1 → tải patch
  `patch applied, chip now reports patch=0x0002` + NVM 20 đoạn →
  `controller ready` (24 s); chạy lại ngay trên chip còn patch 0x2 (đường
  "đã patch", không tải lại patch) → chỉ tải NVM 20 đoạn → `controller ready`;
  sau đó `btattach` QCA setup completed với Patch 0x0002, `hci0` bình thường.

## 4. Kernel driver `qca-fm` + mux trong `hci_qca`

Nguồn: `kernel/fm/qca-fm.c`; vá: `kernel/fm/kernel-fm.patch`;
`CONFIG_RADIO_QCA_FM=y` trong `kernel/novalinux.config`.

- `hci_qca.c`: lưu `qca_fm_hu` khi `qca_open`; thêm packet type `0x14` (FM
  event) vào `qca_recv_pkts` (hlen 2, loff 1, lsize 1, maxlen 260) → gọi
  `qca_fm_hci_rx(skb)`; `qca_fm_hci_send(pkt_type, data, len)` dựng skb với
  `hci_skb_pkt_type` (0x11 lệnh, 0xFD wake) đưa qua `qca_enqueue_and_send`.
- `qca-fm.c`: V4L2 radio `/dev/radio0` (`VFL_TYPE_RADIO`, `V4L2_CAP_RADIO |
  V4L2_CAP_TUNER`); ioctl `VIDIOC_QUERYCAP`, `G/S_TUNER`, `G/S_FREQUENCY`
  (đơn vị 62,5 Hz = kHz×16, dải 87,5–108 MHz); `open` gửi chuỗi §2 (bước
  0–8), `release` gửi DISABLE_RECV + ENABLE_SLIMBUS(0); `G_TUNER` trả
  signal 0..65535 từ `rssi`, rxsubchans stereo/mono; wake `0xFD` khi idle >
  50 ms hoặc khi timeout. Bắt buộc đặt `fm->v4l2_dev.name` trước
  `v4l2_device_register(NULL, …)` (`v4l2-device.c` trả `-EINVAL` nếu name
  rỗng khi `dev == NULL`, làm `/dev/radio0` không được đăng ký — đã sửa
  trong bản build lại 2027-01-02).
- Kconfig: `RADIO_QCA_FM` (bool, phụ thuộc `BT_HCIUART_QCA && VIDEO_V4L2`);
  Makefile `obj-$(CONFIG_RADIO_QCA_FM) += qca-fm.o`.

## 5. Userspace

- `/usr/bin/fmctl` (`tools/fm/fmctl.c`): `fmctl status`, `fmctl tune <MHz>`,
  `fmctl info` — mở `/dev/radio0`, dùng V4L2.
- `nova-hwd fm` / `native/crates/nova-device/src/fm.rs` đã dùng đúng V4L2
  `/dev/radio0` (62,5 Hz, signal 0..65535, stereo) nên tương thích sẵn.

## 6. Việc còn lại

1. **Flash** `out/boot-novalinux-fm.img` (49.045.504 B, sha256 `377b29bc…`)
   qua recovery (chờ người dùng xác nhận — chưa flash), sau đó:
   `ls -l /dev/radio0`, `fmctl info`, `fmctl tune 87.5`, `fmctl status`,
   kiểm tra `dmesg | grep qca-fm`, và BT vẫn chạy (`hci0`).
2. **Âm thanh FM:** route `INTERNAL_FM_RX Audio Mixer MultiMedia1` = 1 +
   capture `MultiMedia1` (hoặc phát trực tiếp `SLIMBUS8_HOSTLESS Capture`
   `00-34`) và nghe qua loa/tai nghe; cần kiểm chứng `btfm_slim` mở port.
3. **Đài thật/anten:** cắm tai nghe 3.5 mm làm anten để có `serv_avble=1`,
   RSSI dương; hiện `rssi=-115, serv=0`.
4. Có thể bổ sung `VIDIOC_S_HW_FREQ_SEEK`/scan và tự động chọn tuyến audio.

## FM1 hardening — 2027-01-02 (continuation)

- Hardened the V4L2/FM-HCI driver source:
  - Require the complete four-byte CMD_COMPLETE payload before reading opcode/status; reject truncated events.
  - Propagate FM IBS wake (0xFD) transport failures instead of continuing with a command that may never reach the controller.
  - Arm the command completion before transmission and read command status under the FM state spinlock.
  - After a timeout, send one wake and wait for the buffered command response; do not blindly transmit a duplicate tune/config command.
  - Protect the tuned-frequency read with the FM command mutex.
- Hardened the QCA UART FM mux:
  - Serialize qca_fm_hu publication, send, and close with a mutex so FM commands cannot dereference a UART context while qca_close() frees it.
  - Validate outbound FM packet length/data and use process-context allocation.
  - Restore QCA UART speeds to init_speed=115200, oper_speed=3000000; the previous 0/0 values were not retained.
- Build checks:
  - drivers/media/radio/qca-fm.o and drivers/bluetooth/hci_qca.o compiled successfully with the Violet ARM64 GCC 12 toolchain.
  - CONFIG_RADIO_QCA_FM=y; System.map exports qca_fm_hci_send and includes qca_fm_hci_rx.
  - Full Image.gz rebuild is still running; the existing out/boot-novalinux-fm.img remains the previous artifact until the full build and repack gates pass.
- Live read-only audio checks on the currently booted kernel:
  - ALSA MultiMedia1 capture opens at 48 kHz, stereo, S16_LE and captured 49,152 frames in one second.
  - INTERNAL_FM_RX Audio Mixer MultiMedia1 is currently Off, Off; Internal FM RX Volume reads 0.
  - This validates PCM capture only, not audible FM output. Do not change mixer state until the FM receiver is active and route rollback is defined.
- No boot/recovery/DTBO/firmware partition was flashed by this continuation.

## FM1 build gate result — 2027-01-02 06:21 (UTC+7)

- Full ARM64 kernel build completed: Image.gz size 19,267,154 bytes, SHA-256 `584e082eae414e29eb97f4b3db207b75a45bd5c0c4c3a85aa7a2bd87543b3dc8`.
- Kernel config confirms CONFIG_RADIO_QCA_FM=y; System.map contains qca_fm_hci_send. The qca-fm and hci_qca objects also passed the direct target build.
- Repacked a separate test image, preserving the previous FM image:
  - `out/boot-novalinux-fm-hardening.img`
  - 49,049,600 bytes
  - SHA-256 `19c0fffed1c69b6c9a982b6d35bdb742942596f6020564a59ccf9a09a9cc7850`
  - boot header/cmdline validation passed (`console=ttyMSM0`, no ttyGS console).
- Existing `out/boot-novalinux-fm.img` was not overwritten. The new image is still not flashed.
- Live phone log currently reports QCA patch 0x2 already loaded and QCA UART setup completed; `/dev/radio0` is still absent because the phone is running the old 4.14.357-openela kernel. The current `/tmp/qca-fwload.log` path is absent, so NVM success is based on the earlier documented probe, not a new log read in this continuation.
