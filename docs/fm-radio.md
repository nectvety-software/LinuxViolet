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

## FM application integration — 2027-01-02

### Rust system app
- Project: `D:\desktop-webapps\VQEAFEngine\apps\fm-radio`
- Package: `out/nova-fm-radio.vqg` (also kept in VQEAFEngine `apps/fm-radio/build/releases/`)
- QEAPP v2, ABI v9, arm64, app id `org.vqeaf.system.fm-radio`, name `Đài FM`.
- Package SHA-256: `7eac1fdf5df8c5325e30a8384a953a82c33c033d82bfaa3b6ee536f1fc207427`.
- SDK validation: valid; installable on Violet. Simulator panel profile 1080x2340; screenshot generated at `apps/fm-radio/build/releases/nova-fm-preview.png`.
- UI includes frequency stepping, play/stop, mute, scan, and three preset taps. Unsupported mute/scan actions now report pending/not supported rather than claiming success.

### Loopback service adapter
- Source: `tools/fm/nova-fm-daemon.c`; static ARM64 binary `out/nova-fm-daemon`.
- Binary SHA-256: `79eec37156100072a224b09fc8ccef3199de8c71e677a09e33db25ce96d12973`.
- Listens only on `127.0.0.1:17850`; exposes STATUS/POWER/TUNE/MUTE/SCAN; V4L2 uses frequency units `kHz * 16`.
- It does not write firmware, GPIO, boot, recovery or DTBO. `POWER 1` opens `/dev/radio0`; `POWER 0` closes it. MUTE and SCAN explicitly return pending/unsupported.

### Real-device test (Redmi Note 7 Pro)
- Copied app and daemon into `/tmp` over the existing SSH link; did not install persistently.
- Executed `QEAF_HEADLESS=1 /usr/bin/qeaf-run /tmp/nova-fm-radio.vqg` on the phone: ABI 9 loaded, `start() = 0`, stop/destroy completed.
- Started daemon temporarily on the phone and launched the app. Daemon log confirmed the Rust app connected to loopback and sent `STATUS`; reply was `OK TUNER=0`.
- Current phone kernel: `4.14.357-openela-perf-ge03e5ba22586-dirty`; `/dev/radio0` is absent. Thus this test proves real-device QEAPP execution and app-to-daemon IPC, not tuner RF reception.
- Non-headless `qeaf-run` could not acquire DRM (`Permission denied`, compositor owns display). UI was visually checked in the 1080x2340 VQEAFEngine simulator.
- No phone partitions or firmware were flashed/written; temporary files and daemon were confined to `/tmp`.

### Remaining FM gates
1. Boot the FM-enabled kernel only after explicit approval; verify `/dev/radio0` and V4L2 querycap.
2. Exercise POWER/TUNE and RSSI with an actual headset antenna.
3. Implement audio routing for `INTERNAL_FM_RX` and confirm playback; do not toggle mixer controls before the tuner is available.
4. Add SEEK/SCAN and RDS only after the controller event protocol is verified.
5. Integrate daemon startup into the rootfs service manager and launch the `.vqg` through the system shell (not direct DRM acquisition).

- Device package-manager validation: `qeaf-install --verify-only /tmp/nova-fm-radio.vqg` returned `OK`, verified QEAPP id/name/version, ABI 9, arm64, entry and permissions. Signature is development `hmac-sha256`; `publisher_signed=0` and `publisher_trusted=0`, so this is not a production publisher-authenticated release.
- Reproducible daemon build command is now in `tools/fm/build-fm-daemon.sh`; temporary patch scripts were removed. `tools/fm/test-fm-app-device.sh` remains as a repeatable `/tmp`-only smoke test.


## FM audio + launcher integration staging — 2027-01-02

### Launcher staging
- Copied the existing verified QEAPP package into `rootfs-overlay/usr/share/qeaf/preload/nova-fm-radio.vqg`.
- This uses the existing `qeaf-preload` `qeaf-install` path. The installer generates `/opt/apps/org.vqeaf.system.fm-radio/app.conf` and `run.sh`; the existing Nova launcher scans `/opt/apps/*/app.conf`, so no launcher UI source changes are required.
- Package SHA-256 remains `7eac1fdf5df8c5325e30a8384a953a82c33c033d82bfaa3b6ee536f1fc207427`.

### Conditional broker startup
- Added `rootfs-overlay/usr/bin/nova-fm-service` and a guarded call in `rootfs-overlay/init` after Bluetooth controller setup.
- It waits up to 20 seconds for character device `/dev/radio0`; if absent, it logs that the FM kernel gate is unmet and exits without starting the broker.
- When present, it starts the loopback-only `nova-fm-daemon` and records PID/log under `/run` and `/tmp`.
- The broker binary in the overlay is byte-identical to the previously tested static ARM64 binary (SHA-256 `79eec37156100072a224b09fc8ccef3199de8c71e677a09e33db25ce96d12973`).

### Validation and safety
- `sh -n` passed for both `rootfs-overlay/init` and `nova-fm-service`.
- `cmp` confirms both staged artifacts are identical to `out/` builds; SHA-256 checks passed.
- The phone is still on `4.14.357-openela-perf-ge03e5ba22586-dirty` and has no `/dev/radio0`. Therefore the new kernel tuner gate is NOT yet confirmed.
- FM mixer controls remain untouched. The documented candidate path is `INTERNAL_FM_RX Audio Mixer MultiMedia1` with the MultiMedia1 capture stream, but this is not yet proven audible on the Violet speaker/headset. Do not enable it until the new kernel passes tuner open/tune and an audio rollback test is prepared.
- No phone files, persistent app install, partitions, firmware or GPIO were changed in this staging step.


### FM launcher image build — 2027-01-02

- `make_rootfs.sh` completed and produced a valid LZMA initramfs; `xz -t` passed.
- To stay under the Violet boot image size ceiling, the browser binary was deferred from this FM test image only: retained at build-host path `/root/build/fm-deferred/nova-browser`; it remains in source/build outputs and the previous FM hardening image is unchanged.
- Repacked a separate RAM-test image: `out/boot-novalinux-fm-launcher.img`.
  - Size: 49,197,056 bytes (46.9 MiB).
  - SHA-256: `6d348786fd1ff9d110325f0e55c0b14fccfaadfad14bff4a92c76c343c9991db`.
  - Kernel Image.gz SHA-256: `584e082eae414e29eb97f4b3db207b75a45bd5c0c4c3a85aa7a2bd87543b3dc8`.
  - DTB image SHA-256: `c83409e823f31f8297dc3ccea61045351bd0675ea656b2bbe7771a8f91ffa388`.
  - Initramfs SHA-256: `0498a38eb57ce1d07781086f5e073ed31f14030b89f55f227985694da65433fd`.
- Image verification passed: header/cmdline check, LZMA integrity, and CPIO membership checks for `/init`, `nova-fm-daemon`, `nova-fm-service`, and the preloaded `nova-fm-radio.vqg`.
- This is still only a built image. The handset remains on the previous 4.14.357-openela kernel; `/dev/radio0` is absent there. No `fastboot boot` or flash operation has been performed.
- Audio route activation remains intentionally unimplemented pending real tuner-open/tune confirmation; no `tinymix` controls are changed by boot startup or the FM broker.
