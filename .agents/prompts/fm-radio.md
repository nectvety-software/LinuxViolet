# Prompt — Đài FM WCN3990 (FM-HCI trên UART Bluetooth)

Bạn là AI agent đang làm việc trên NovaLinux/LinuxViolet tại
`D:\os-system\LinuxViolet`. Prompt này tóm tắt **luật bắt buộc** cho mảng Đài
FM trên Redmi Note 7 Pro (`violet`) bàn giao ngày 2027-01-02. Tài liệu chi
tiết: `docs/fm-radio.md`, `docs/bluetooth.md` (mục FM-HCI),
`kernel/fm/README.md`, `CHANGELOG/2027-01-02.md`.

## 1. Kiến trúc

- Khối FM nằm trong combo **WCN3990 (Cherokee)**, điều khiển bằng **FM-HCI
  trên cùng UART Bluetooth `/dev/ttyHS0`** — không có tuner I²C rời, không
  bật `CONFIG_V4L2_RADIO` kiểu cũ.
  - host → chip: `0x11` + opcode LE16 + plen + params
  - chip → host: `0x14` + evt + plen + params (evt 0x0F CMD_COMPLETE, 0x10
    CMD_STATUS, 0x01 TUNE_STATUS)
  - opcode = `(OGF << 10) | OCF`; OGF 0x13 RECV, 0x15 COMMON, 0x3F DIAG.
- **Wake:** lõi FM ngủ sau ~100–200 ms rảnh — phải gửi byte `0xFD` trước lệnh
  (driver làm khi idle > 50 ms hoặc khi timeout). Lệnh gửi lúc ngủ bị xếp
  hàng và chỉ xử lý sau khi wake; đừng chờ ≥ 200 ms giữa hai lệnh mà không
  wake.
- **Audio:** SLIMbus của WCN3990 (`btfm_slim_wcn3990`, DAI `btfm_fm_slim_tx`,
  backend `LPASS_BE_SLIMBUS_8_TX` = `SLIMBUS8_HOSTLESS Capture` 00-34); lệnh
  `ENABLE_SLIMBUS(1)` bật cổng audio. Mixer `INTERNAL_FM_RX Audio Mixer
  MultiMedia1` + `tinycap` MultiMedia1 đã thu được trên máy; driver chưa tự
  nối tuyến này (`docs/fm-radio.md` §6).

## 2. Firmware (bắt buộc trước khi FM-HCI hoạt động)

- `crbtfw21.tlv` (patch 0x0002, 928 đoạn 243 B) phải nạp qua EDL
  (`0xFC00`/subcmd 0x1E) nếu chip đang patch 0x0001; chip giữ patch qua warm
  reboot, mất sau cold boot.
- `crnv21.bin`: sửa **tag 17** (`data[0] &= ~0x80` tắt SIBS, `data[2] = 0`
  baud 115200) và **tag 27** (`data[0] &= ~0x01` tắt deep sleep) trước khi
  nạp, nếu không chip vào IBS sleep (`0xFD`/frame reassembly failed).
- `qca-fwload` (`tools/bt/qca-fwload.c`) chạy trong `rootfs-overlay/init`
  **trước** `btattach`; mọi lỗi không được fatal (exit 0), log ở
  `/tmp/qca-fwload.log`. Khi parse version VSE phải dùng `plen >= 14` (không
  phải 15) để không nạp lại patch lên chip đã patch (gây treo UART).

## 3. Kernel + userspace

- `hci_qca.c` chỉ thêm mux nhỏ: lưu `qca_fm_hu`, gói `0x14` trong
  `qca_recv_pkts` → `qca_fm_hci_rx()`, xuất `qca_fm_hci_send()`. Vá nằm ở
  `kernel/fm/kernel-fm.patch`, nguồn driver ở `kernel/fm/qca-fm.c`,
  `CONFIG_RADIO_QCA_FM=y` trong `kernel/novalinux.config`.
- `qca-fm` đăng ký `/dev/radio0` (V4L2 radio, 62,5 Hz = kHz×16, 87,5–108
  MHz). `open` gửi ENABLE_SLIMBUS(1) → ENABLE_RECV → SET_RECV_CONF
  `{0,0,2,0,87500,108000}` → SET_MUTE_MODE → SET_STEREO_MODE →
  SET_EVENT_MASK 0x07 → SET_ANTENNA 0 → tune; `release` gửi DISABLE_RECV +
  ENABLE_SLIMBUS(0). Không giữ FM mở khi Bluetooth đang truyền dữ liệu lớn.
- `fmctl` (`tools/fm/fmctl.c`): `info`, `tune <MHz>`, `status`. Không tạo
  binary mới ghi đè `/dev/radio0`; giữ tương thích `nova-hwd fm` /
  `native/crates/nova-device/src/fm.rs`.

## 4. Trạng thái & kiểm thử

- Ảnh `out/boot-novalinux-fm.img` (49.045.504 B, sha256 `377b29bc…`) đã
  build nhưng **chưa flash** (máy vẫn chạy boot `4e06d4cb…` không có
  `/dev/radio0`). **Không flash nếu người dùng chưa xác nhận rõ ràng**; mọi
  lần flash theo `.agents/nap-rom-recovery.md` (backup p76/p50, `flash-image
  boot`, xác minh, xoá BCB p50).
- Chỉ kiểm chứng được bằng probe userspace: chuỗi FM-HCI trả CC status=0,
  TUNE 87.5 MHz → `TUNE_STATUS freq=87500 rssi=-115 serv=0` (cần tai nghe làm
  anten để có đài thật). `qca-fwload` đã chạy thật: patch 0x1→0x2 + NVM 20
  đoạn, `btattach` QCA setup completed.
- Sau khi flash: kiểm `ls -l /dev/radio0`, `fmctl info`, `fmctl tune 87.5`,
  `fmctl status`, `dmesg | grep qca-fm`, và xác nhận BT (`hci0`) vẫn hoạt
  động.
