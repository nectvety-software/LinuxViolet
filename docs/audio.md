# Âm thanh trên violet (SM6150)

## 1. Kiến trúc

- **ADSP (LPASS)**: PIL nạp `adsp.mdt` + `adsp.b00..b27` từ `/lib/firmware`
  (`qcom,lpass@62400000`, `qcom,firmware-name = "adsp"`). Audio đi qua
  APR/GLINK (`apr_audio_svc`) tới các dịch vụ `q6afe`, `q6asm`, `q6adm`.
- **Codec**: Bolero + **WCD937x** (tai nghe, micro) trên SoundWire
  (`rx_swr_master`/`tx_swr_master` trong `sm6150-audio-overlay.dtsi`).
  Violet tắt WSA macro; loa ngoài dùng **TAS2563** (I2C `qupv3_se4`, MI2S).
- **Kernel**: toàn bộ `techpack/audio` (machine `sm6150-asoc-snd`, bolero,
  wcd937x, tas2563, q6afe/q6asm/q6adm, swr-mstr) đã được build vào
  `Image.gz`; không cần module rời.
- **Userland**: `alsa-lib` + `alsa-utils` (aplay/amixer/speaker-test),
  `tinyalsa` (tinymix/tinyplay), `mpg123`, `bluez-alsa` (BlueALSA).

## 2. A2DP qua Bluetooth (không cần soundcard)

BlueALSA nhận PCM từ ALSA client, mã hoá SBC và đẩy thẳng tới tai nghe qua
L2CAP — **không phụ thuộc ADSP/WCD937x**, nên dùng được ngay cả khi card nội
bộ chưa lên.

- `init` khởi động `dbus-daemon`, `bluetoothd`, rồi
  `bluealsad -p a2dp-source` (log `/tmp/bluealsa.log`).
- Ghép đôi bằng `bluetoothctl` (qua SSH RNDIS):

```sh
bluetoothctl
power on
agent on
default-agent
scan on
pair <MAC>
trust <MAC>
connect <MAC>
```

- Phát thử và phát nhạc:

```sh
bt-audio list                     # các PCM BlueALSA đang mở
bt-audio tone <MAC> 440           # sine 440 Hz, kiểm tra A2DP
bt-audio play <MAC> /opt/music/foo.mp3
```

- PCM tương ứng: `bluealsa:DEV=<MAC>,PROFILE=a2dp`. Có thể dùng trực tiếp:
  `aplay -D "bluealsa:DEV=<MAC>,PROFILE=a2dp" file.wav`
  hoặc `mpg123 -o alsa -a "bluealsa:DEV=<MAC>" file.mp3`.
- Codec: SBC mặc định; BlueALSA 5.0 hỗ trợ thêm AAC, aptX, LDAC, LC3 nếu
  tai nghe đồng ý (libs đã có trong image).
- **HFP/gọi điện**: BlueALSA có sẵn profile HFP nhưng `init` chưa bật
  (chỉ `a2dp-source`), vì cần SCO (controller phải định tuyến SCO qua HCI)
  và một telephony stack để có cuộc gọi. Hiện chưa có → không có tiếng/micro
  cho cuộc gọi. Có thể thử `bluealsad -p a2dp-source -p hfp-ag` bằng tay.

## 3. Soundcard nội bộ (ADSP + WCD937x/TAS2563)

- Card kỳ vọng: `sm6150-asoc-snd` (`/proc/asound/cards`), mixer qua
  `tinymix`.
- Chẩn đoán tự động lúc boot (sau 3 s) và ghi `/opt/state/audio-boot.log`:

```sh
audio-probe
```

Nội dung: `/proc/asound/cards`, `/proc/asound/pcm`, `/dev/snd`, thiết bị
SoundWire, firmware ADSP, dmesg lọc `adsp|asoc|wcd|swr|q6|apr`, và toàn bộ
mixer (`tinymix`).

- Trạng thái hiện tại: driver + firmware ADSP có trong image, nhưng **chưa
  kiểm chứng live** rằng card đăng ký. Nếu không thấy card:
  - `dmesg | grep -i adsp`: lỗi PIL/firmware (`adsp.mdt` thiếu, sai vùng nhớ).
  - `dmesg | grep -i swr`: SoundWire master/slave không lên.
  - `dmesg | grep -i wcd`: codec WCD937x probe lỗi regulator/clock.
- **Chặn còn lại cho phát loa/tai nghe**: ACDB calibration và routing mixer.
  Android dùng HAL (`/vendor/etc/acdbdata/*.acdb` + `mixer_paths.xml`) để nạp
  cal qua `/dev/msm_audio_cal` và chọn đường ra; OS này chưa có loader/UCM
  tương đương. Vì vậy card có thể tồn tại nhưng `aplay`/`speaker-test` chưa
  chắc ra tiếng.
- Hướng tiếp: port audcal/ACDB loader + UCM cho SM6150, hoặc chuyển sang
  driver qdsp6 mainline (q6afe/q6apm) vốn không cần ACDB cho PCM cơ bản.

## 4. Lệnh nhanh

| Lệnh | Việc |
|---|---|
| `audio-probe` | Dump card/mixer/dmesg audio |
| `tinymix` | Liệt kê/đặt mixer control CAF |
| `tinyplay file.wav -D 0 -d 0` | Phát WAV qua card 0 (ADSP) |
| `speaker-test -D hw:0,0 -t sine -f 440 -l 1` | Sine ra card nội bộ |
| `bt-audio list/tone/play` | A2DP qua BlueALSA |
| `bluealsa-aplay --list-pcms` | PCM Bluetooth đang mở |

## 5. Build

`build/make_rootfs.sh` tải và giải nén (Alpine aarch64): `alsa-lib`,
`alsa-ucm-conf`, `alsa-utils`, `bluez-libs`, `bluez-alsa`,
`bluez-alsa-utils`, `tinyalsa`, `mpg123`(+libs), `sbc`, `fdk-aac`,
`libfreeaptx`, `liblc3`, `libldac`, `opus`, `spandsp`, `fftw-single-libs`,
`dialog` và các lib phụ thuộc. Kiểm tra bắt buộc: `bluealsad`, `mpg123`,
`aplay`, `tinymix`, `libasound.so.2`, plugin `libasound_module_pcm_bluealsa.so`.
ADSP firmware (`adsp.*`) được copy từ dump stock như mô tả ở `wifi.md` §10.

## 6. Xử lý sự cố

| Hiện tượng | Nguyên nhân thường gặp | Kiểm tra |
|---|---|---|
| `bt-audio list` rỗng | Chưa pair/connect, bluealsad chết | `/tmp/bluealsa.log`, `bluetoothctl info` |
| `mpg123: ... No such device` | bluealsad chưa chạy hoặc sai MAC | `ps`, `bluealsa-aplay -L` |
| A2DP ngắt sau vài giây | Wi-Fi/BT cùng 2.4 GHz nhiễu, nguồn | thử file ngắn, đổi kênh Wi-Fi |
| Không có `/proc/asound/cards` | ADSP không boot, firmware thiếu | `audio-probe`, `dmesg \| grep adsp` |
| Có card, im tiếng | Thiếu ACDB/routing | `tinymix`, so với mixer_paths của violet |
