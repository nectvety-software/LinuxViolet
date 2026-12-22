# Âm thanh trên violet (SM6150)

> **Cập nhật 2026-12-18:** soundcard `sm6150idpsndcar` đã đăng ký; route tai
> nghe WCD937x, **loa ngoài TAS2563** (`PRI_MI2S_RX`, aux codec
> `tas2563.3-004c`) và **micro WCD937x AMIC1** (TX CDC DMA, ADC0/DEC0) đều
> **đã phát/ghi thực tế** — phục vụ giọng nói Nova AI (`nova-audio-route`).
> Trạng thái chuẩn: `HARDWARE_AUDIT.md`.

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
- **ADSP chỉ được nạp khi có ai đó yêu cầu** (`subsystem_get("adsp")`).
  Android init ghi `/sys/kernel/boot_adsp/boot = 1`; NovaLinux thiếu bước này
  nên ADSP ở trạng thái `OFFLINING`, APR không tạo các thiết bị con
  (`q6core-audio/sound`, bolero...) và **không có soundcard**. `rootfs-overlay/init`
  giờ ghi giá trị đó trước khi chạy `audio-probe`. Sau khi nạp tay:
  `cat /sys/bus/msm_subsys/devices/subsys0/state` → `ONLINE` và
  `/proc/asound/cards` có `0 [sm6150idpsndcar]` (`sm6150-idp-snd-card`).
  Card đăng ký kèm cảnh báo route WSA (`no sink widget found for WSA_SPK2 OUT`)
  vì violet không dùng WSA.
- **Route tai nghe (WCD937x) đã chạy**: `/usr/bin/audio-route` (gọi từ
  `/init` sau khi nạp ADSP) áp đúng chuỗi mixer của Android
  (`mixer_paths_idp.xml`, path `headphones`): `RX_MACRO RX0/RX1 MUX = AIF1_PB`,
  `RX_CDC_DMA_RX_0 Channels = Two`, `RX INT0_1/INT1_1 MIX1 INP0 = RX0/RX1`,
  `RX INT0/INT1 DEM MUX = CLSH_DSM_OUT`, `RX_COMP1/2 = 0`,
  `HPHL/HPHR_COMP = 1`, `HPHL/HPHR_RDAC = 1`, và nối
  `RX_CDC_DMA_RX_0 Audio Mixer MultiMedia1 = 1` +
  `PRI_MI2S_RX Audio Mixer MultiMedia1 = 1` (đường MI2S của amp loa TAS2563).
  Bằng chứng: `speaker-test -D hw:0,0` trả rc=0, `/proc/asound/card0/pcm0p/sub0/status`
  → `state: RUNNING`; các app media/trình duyệt cũng mở đúng PCM này
  (`owner_pid` = tiến trình audio service).
- **Volume hệ thống**: `/usr/bin/volume-set N` (persist `/opt/state/volume`)
  áp đồng thời softvol master của PCM mặc định (`/etc/asound.conf`,
  control `SoftMaster`) và gain PA tai nghe WCD937x (`HPHL/HPHR Volume`).
  Shell, launcher và browser đều gọi helper này; `audio-route` khôi phục mức
  đã lưu sau khi card lên.
- Không có route đầy đủ thì `afe_port_start` bị ADSP trả `ADSP_EBADPARAM`
  (`afe_get_cal_topology_id: cal_type 8/9 not initialized for this port`)
  và mọi trình phát im lặng.
- **Chặn còn lại**: ACDB calibration (`q6asm_send_cal: cal_block is NULL`)
  chỉ là cảnh báo cho các port này - PCM vẫn chạy - nhưng vẫn cần cho topology
  đầy đủ. Route loa ngoài: DT đang dùng bản IDP nên đường loa khai báo WSA
  (`WSA_CDC_DMA_RX_0`, `WSA_SPK1/2 OUT`) trong khi violet không có WSA; loa
  ngoài thật là TAS2563 (I2C `3-004c`, driver probe OK) nhưng amp này không
  nằm trong `qcom,codec-aux-devs` của card nên không có widget/kcontrol riêng
  và có thể bị mute. Đường `PRI_MI2S_RX` mở được stream (DRAINING/RUNNING)
  nhưng chưa xác minh được là loa kêu.
- Dữ liệu tham khảo có sẵn trên máy build (không chép vào repo vì là blob
  độc quyền): `/root/lineageos-src/vendor/xiaomi/violet/proprietary/vendor/etc/acdbdata`
  (1.7 MB), `/root/lineageos-src/device/xiaomi/violet/configs/audio/mixer_paths_idp.xml`
  và `audio_platform_info_intcodec.xml`. Cây nguồn tương ứng cũng có ở
  `D:\os-system\lineageos-src` (chỉ gồm device/hardware/vendor, không có
  kernel hay audio HAL).
- Hướng tiếp: port audcal/ACDB loader cho SM6150 (parse `.acdb` + ioctl
  `/dev/msm_audio_cal`, struct trong `techpack/audio/dsp/audio_cal_utils.h`),
  hoặc chuyển sang driver qdsp6 mainline (q6afe/q6apm) vốn không cần ACDB cho
  PCM cơ bản.


### Cập nhật 2026-12-18 — loa TAS2563 và mic WCD937x đã kiểm chứng

- **Loa ngoài TAS2563 (VERIFIED):** amp là aux codec của card (`tas2563.3-004c`,
  DAI `PRI_MI2S_RX`), có đủ kcontrol `Configuration` (0..255),
  `Amp Output Level` (0..22), `Program`, `Calibration`; cổng `PRIM_MI2S_RX`
  có `Channels` (`One..Eight`), `SampleRate` (`KHZ_8..KHZ_192`), `Format`
  (`S16_LE..`). `/usr/bin/nova-audio-route speaker` đặt
  `PRI_MI2S_RX Audio Mixer MultiMedia1 On`, `PRIM_MI2S_RX Channels One`,
  `SampleRate KHZ_48`, `Format S16_LE`, `Configuration 0`, `Amp Output Level 0`
  → phát WAV qua `aplay -D hw:0,0` nghe rõ; loopback qua mic đo peak 8306,
  rms 386. Cây tham chiếu `D://os-system//REDMI-NOTE-7-PRO//drives`
  (`drv-audio/tas2563.rs`, `lpass.rs`) cho tên control/DAI (Rust `no_std`,
  không link vào LinuxViolet).
- **Micro WCD937x (VERIFIED):** `nova-audio-route mic` đặt
  `TX DEC0 MUX SWR_MIC`, `TX SMIC MUX0 ADC0`, `ADC1_MIXER Switch On`,
  `TX_CDC_DMA_TX_3 Channels One`, `TX_AIF1_CAP Mixer DEC0 On`,
  `MultiMedia1 Mixer TX_CDC_DMA_TX_3 On`, `ADC1 Volume 8`,
  `TX_DEC0 Volume 84` (theo `wcd9375.rs`/`soundwire.rs` và path `amic1` của
  `mixer_paths_idp.xml`). `arecord -D hw:0,0 -f S16_LE -r 16000 -c 1 -t wav -d 5`
  ghi được tiếng nói rõ; loopback TTS 16 kHz mono rms 489 / peak 7594. Gain
  ADC 15/DEC 110 gây clip → hạ về ADC 8 / DEC 84. Lưu ý `TX SMIC MUX0` phải
  là `ADC0` (từng sót `ADC2` làm ghi im lặng).
- **`tinyalsa`:** luôn `tinymix -D 0 …`; mỗi lệnh ≈ 0,16 s. `audio-route` (tai
  nghe + `volume-set`) ≈ 4,5 s nên `nova-audio-route` chỉ gọi lại khi
  `HPHL_RDAC Switch` chưa `On`.
- **PCM mặc định im lặng:** `aplay -D default` đi qua plug → softvol
  (`SoftMaster` tạo ở 99 khi mở im lặng) → dmix 48 kHz, trong khi `media=10`
  → loopback chỉ peak 44. Ứng dụng giọng nói Nova AI phát trực tiếp
  `hw:0,0` và tự tính biên độ espeak từ `/opt/state/volume_state`.
- **Giọng nói:** `espeak-ng 1.52.0-r1` + `pcaudiolib` (kho community Alpine,
  data `/usr/share/espeak-ng-data` 19,2 MB, giọng `vi`, `vi-vn-x-central`,
  `vi-vn-x-south`); nhận dạng `whisper-cli` (whisper.cpp 1.7.6 static zig,
  `/usr/bin/whisper-cli`, sha256 `b7ece91a…`) với
  `/opt/model/ggml-base-q5_1.bin` (bền trên `mmcblk0p87`). Chi tiết:
  `docs/nova-ai.md` § Giọng nói.

## 4. Lệnh nhanh

| Lệnh | Việc |
|---|---|
| `audio-probe` | Dump card/mixer/dmesg audio |
| `tinymix` | Liệt kê/đặt mixer control CAF |
| `tinyplay file.wav -D 0 -d 0` | Phát WAV qua card 0 (ADSP) |
| `speaker-test -D hw:0,0 -t sine -f 440 -l 1` | Sine ra card nội bộ |
| `nova-audio-route voice` | Mixer loa TAS2563 + mic WCD937x (voice/speaker/mic/status) |
| `aplay -q -D hw:0,0 file.wav` | Phát thẳng PCM (bỏ softvol mặc định) |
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

## 7. Chia sẻ thiết bị qua dmix + asound.conf trong chroot trình duyệt (2026-12-15)

- `/etc/asound.conf` nay có thêm `pcm.dmixa` (type dmix) nằm **dưới**
  softvol: `default -> plug -> softvol(SoftMaster) -> dmixa -> hw:0,0`.
  Nhờ vậy trình duyệt, media player và đường thoại/VoIP dùng chung thiết
  bị thay vì tranh nhau `hw:0,0` độc quyền (một client giữ máy là các
  client khác mất tiếng).
- (Lịch sử) Chromium trong chroot `/opt/chromeroot` cũ đã được gỡ khỏi OS
  (2026-12-19); mọi app hiện tại đều dùng `/etc/asound.conf` của host. Toàn
  bộ app dùng chung thanh âm lượng hệ thống (`nv_volume_*` +
  `/usr/bin/volume-set`, đã gồm gain thoại/VoIP) kể cả khi đang gọi.

## 8. Điều khiển riêng chuông/báo thức (`.vqe` `org.novalinux.alert`) (2026-12-18)

- `/etc/asound.conf` có thêm 2 PCM softvol riêng `ring` (`RingMaster`) và
  `alarm` (`AlarmMaster`) trên cùng dmix; Media vẫn dùng `SoftMaster`.
  `audio-route`/`volume-set` giữ PA tai nghe cố định 16 để 3 luồng độc lập.
- Thư viện `org.novalinux.alert` (`nova-alert.h/.c`): phát tone dựng sẵn
  (chime/notify/alarm/urgent) hoặc WAV/MP3 qua `aplay`/`mpg123 -a ring|alarm`,
  lặp/dừng, tôn trọng DND (chuông) và bỏ qua mute/DND (báo thức), điều chỉnh
  volume riêng không đổi luồng đang chọn ở Control Center, giữ marker active
  để phím cứng/HUD điều khiển đúng luồng. Chi tiết: [`audio-alert.md`](audio-alert.md).

## 9. Âm lượng riêng cho Nhạc/Video (`.vqe` `org.novalinux.media-volume`) (2026-12-18)

- PCM `mediaplay` (`plug -> dmixa`, bỏ qua `SoftMaster`) dành cho trình phát
  native; `org.novalinux.media-volume` đọc mức Media trung tâm và scale PCM
  S16 trong tiến trình phát với ramp ngắn (không click), giữ marker Media để
  phím cứng/HUD/Control Center điều khiển đúng luồng.
- Rust Music dùng hook `nova_media::set_audio_processor` + mpg123 remote
  `VOLUME`; Rust Video scale từng chunk resample trước khi gửi `aplay -D
  mediaplay`; C `nova-music` bơm WAV qua `aplay -D mediaplay` (scale thư viện)
  và dùng mpg123 remote cho MP3. Chi tiết: [`media-volume.md`](media-volume.md).

## 10. ALSA kernel uAPI trong Nova Native (2026-12-21)

- `native/crates/nova-device/src/audio.rs` dùng trực tiếp PCM/control uAPI,
  không cần alsa-lib. ABI layout được kiểm bằng C probe với header kernel
  SM6150 4.14: `native/tests/alsa_uapi_probe.c`.
- Probe xác nhận `snd_xferi` có `result` ở byte 0, `buf` ở byte 8 và `frames`
  ở byte 16. Rust layout cũ đặt `result` cuối nên ioctl PCM báo sai số frame;
  struct Rust đã được sửa theo header kernel.
- Chạy probe trong WSL/Linux:

  ```sh
  gcc -std=c11 -Wall -Wextra -Werror -Wno-error=cpp \
    -I/root/lineageos-src/kernel/xiaomi/sm6150/include/uapi \
    -I/root/lineageos-src/kernel/xiaomi/sm6150/include \
    native/tests/alsa_uapi_probe.c -o /tmp/nova-alsa-uapi-probe
  /tmp/nova-alsa-uapi-probe
  ```

  Kết quả mong đợi: `ALSA_UAPI_PROBE_PASS kernel=SM6150-Linux-4.14`.
  Các static assert cũng đã compile với arm64 target headers:

  ```sh
  K=/root/lineageos-src/kernel/xiaomi/sm6150
  aarch64-linux-gnu-gcc-12 -std=c11 -Wall -Wextra -Werror -Wno-error=cpp \
    -I"$K/arch/arm64/include/uapi" -I"$K/include/uapi" \
    -I"$K/arch/arm64/include" -I"$K/include" \
    -c native/tests/alsa_uapi_probe.c -o /tmp/nova-alsa-uapi-probe-aarch64.o
  ```
- `nova-init` chỉ dùng TAS2563 firmware từ `rootfs-overlay/lib/firmware`;
  firmware ADSP/WLAN trên ảnh native đến từ phân vùng chính thức gắn chỉ đọc
  lúc chạy. Nguồn và giới hạn kiểm chứng được ghi ở
  [`FIRMWARE_INVENTORY.md`](FIRMWARE_INVENTORY.md).
- Test workspace trên host xác nhận parse/WAV/tone và ABI layout. Route loa,
  tai nghe và mic trên bản Rust cần tiếp tục xác nhận bằng log/âm thanh trên
  violet; test host không thay cho bằng chứng phần cứng.


## 11. Kiểm chứng trên violet (2026-12-21, Nova Native)

- **Thứ tự boot ADSP:** phải boot ADSP sau khi modem/service locator đã lên
  (native `nova-init` chờ modem ONLINE + 2 s, fallback 16 s). Boot ở 1 s làm
  ADSP bỏ lỡ `msm/adsp/audio_pd`; `lpi_pinctrl` defer `-517`, không có card.
- **Firmware:** ADSP/WLAN lấy từ phân vùng modem chính thức read-only; riêng
  `wlan/qca_cld/WCNSS_qcom_cfg.ini` và `tas2563_uCDSP.bin` nằm trong
  `rootfs-overlay/lib/firmware`. Thiếu WCNSS config làm `icnss` probe fail.
- **Kết quả đo:** `/proc/asound/cards` → `sm6150-idp-snd-card`;
  `audio-route` áp route tai nghe + loa TAS2563 với 0 cảnh báo; `aplay` WAV và
  PCM raw `mediaplay` trả 0; PCM `state: RUNNING` với `hw_ptr` tiến.
- **Giới hạn:** `nova-music` phát WAV tốt; MP3 cần `mpg123` chưa có trong ảnh
  native (port decoder/remote mpg123 là việc tiếp theo).

## 12. Audio service OS/ABI — `nova-audiod` + QEAF ABI v11 (2026-12-22)

- **OS service:** `nova-audiod` (`native/crates/nova-device/src/bin/nova-audiod.rs`,
  logic trong `src/audio_service.rs`) là tiến trình duy nhất sở hữu soundcard
  `sm6150-idp-snd-card` (LPASS/ADSP → Bolero → WCD9375 + TAS2563). Nó chờ card
  đăng ký (tối đa 90 s), mở mixer uAPI `/dev/snd/controlC0`, áp route
  `route_headphone()` (WCD9375 RX/HPH) + `route_speaker()` (TAS2563
  `PRI_MI2S`) giống `audio-route` cũ, rồi phục vụ Unix socket
  `/run/nova/audio.sock` (quyền 0666). `init.toml` chạy service `audiod` thay
  cho one-shot `audio-route`; binary `audio-route`/`nova-audio-route` vẫn giữ
  làm công cụ chẩn đoán tay.
- **Giao thức socket:** dòng lệnh điều khiển `PING`, `STATUS`, `ROUTE
  auto|headphone|speaker|mic|voice`, `VOLUME GET`, `VOLUME SET 0..100`; sau
  `OPEN playback|capture <rate> <channels>` (S16_LE interleaved, 8–192 kHz,
  1–8 kênh) kết nối chuyển sang luồng PCM thô. Mỗi lúc chỉ một playback và
  một capture đang mở (hardware PCM độc quyền); người mở thứ hai nhận
  `ERR -9 busy`, chưa có card nhận `ERR -10 not_ready`, stream đóng thì slot
  được giải phóng. Lỗi dùng chung mã với QEAF (`-1` generic, `-2` perm, `-3`
  arg, `-4` limit, `-5` state, `-6` id, `-7` I/O, `-8` again, `-9` busy,
  `-10` not_ready).
- **Route & volume:** mở capture lần đầu tự áp `route_mic(8, 84)` (WCD937x
  AMIC1 `TX DEC0 MUX=SWR_MIC`, `TX SMIC MUX0=ADC0`, `TX_CDC_DMA_TX_3`).
  Playback scale PCM S16 theo mức Media hiệu dụng trong
  `/opt/state/volume_state` (tôn trọng `muted`, fallback
  `/opt/state/volume`); `VOLUME SET` ghi nguyên tử `volume_state` dưới
  `volume.lock` (giữ ring/alarm/call/selected/dnd, bump `seq`, xoá mute khi
  tăng > 0) và mirror file `volume` cũ, nên HUD/phím âm lượng của shell thấy
  ngay. `--state-dir`/`NV_VOLUME_STATE_DIR` dùng cho test cô lập.
- **QEAF ABI v11:** `qeaf_app_api_v11` là superset byte-identical của v10,
  thêm 8 entry: `audio_open`, `audio_write`, `audio_read`, `audio_close`,
  `audio_set_volume`, `audio_get_volume`, `audio_set_route`, `audio_status`
  (handler `tools/qeaf/src/qeaf_host.c`, wrapper header `qeaf_audio.h`, kiểu
  module/input/permission trong `qeaf_native_abi.h`). Quyền mới:
  `audio.playback` (1<<7) và `audio.capture` (1<<8); mọi call kiểm tra quyền,
  stream non-blocking (write/read trả `-8 AGAIN` khi đầy), tối đa 2 handle/app.
  Host mở socket tới `nova-audiod` (`NOVA_AUDIO_SOCKET` override cho test),
  đóng stream khi app thoát hoặc `qeaf-run` handoff Home/Recents/Control để
  app kế tiếp mở được thiết bị. App vẫn freestanding, không mở `/dev/snd`;
  ABI không có decoder (app cung cấp PCM S16_LE). ABI v2–v10, loader,
  `qeaf-verify`, `qeaf-verify` manifest và `nova-package` giữ nguyên, nhận
  thêm `abi_version 11`, quyền `audio.playback`/`audio.capture` (và
  `ui.overlay` trong verifier); SDK `qen.py` thêm import `qeaf_app_api_v11`.
- **Kiểm thử:**
  - Rust host: `cargo test -p nova-device --target x86_64-unknown-linux-gnu`
    — 41 test pass, gồm protocol/stream mock, busy guard, volume state nguyên
    tử nhiều trường.
  - QEAF host (`tools/qeaf/test-host.sh`, `nova-audiod --mock`): ABI11_OK —
    `V11-OPEN 1`, `V11-BUSY -9`, `V11-WRITE 1920`, `V11-CAP-OPEN 1`,
    `V11-READ 320`, `V11-VOL-GET 60`, `V11-STATUS mock=1 ... route=speaker
    volume=60`, `ABI11_PERMISSION_OK` (mọi call `-2` khi thiếu quyền).
  - Máy thật violet (SSH, upload `/tmp` — **không flash**): `nova-audiod`
    báo `sm6150 card ready (WCD9375/TAS2563 routes applied)`, probe ABI v11
    qua `qeaf-run` arm64 chạy đủ: `V11-OPEN 1`, `V11-WRITE 1920`,
    `V11-BUSY -9`, `V11-CAP-OPEN 1`, `V11-READ 320`, `V11-CLOSE 0`,
    `V11-VOL-GET 60`, `V11-ROUTE 0`, status `mock=0 card=1 playback=0
    capture=0 route=speaker volume=60 muted=0`; PCM playback/capture sau đó
    `closed`. Test dùng `--state-dir /tmp/...` nên không đổi volume/state
    thật trong `/opt/state`.
  - **Đã flash qua recovery (2026-12-22 07:29 UTC+7):** build
    `NATIVE_GUI=1 NATIVE_SSH=1 NATIVE_HW=1 NATIVE_WIFI=1 NATIVE_MEDIA=1
    NATIVE_GPU=1` →
    `out/native/initramfs-nova-native-audio.cpio.lzma` sha256
    `78a220cfb9dcd40df9041ee80bae34986cb0c474458ed44517f05d3173d8bf3a`
    (26.987.263 B) → `out/boot-nova-native-audio.img` sha256
    `e5d1bdc49b4bb5da9e8cb442caf2bec85ebc85c8c9f6f834c6ba194997b34a1c`
    (46.555.136 B, `boot_verify=OK`). Recovery backup p76
    `D:\backups\violet-before-flash-audio-20261222\boot-p76-2f14746e.img`
    (partition sha `2f14746e…`) + p50 `misc-p50-before.img`; `flash-image boot`
    báo `VERIFIED`, p50 zero (`e5a00aa9…`), reboot lên `violet-linux`.
    Sau flash: `nova-audiod` chạy (`/usr/bin` sha `8dccf824…`),
    `qeaf-run` sha `a7f871d2…`, `qeaf-verify` sha `08fed69c…`, shell
    `ad193019…`, soundcard `sm6150idpsndcar`, GPU firmware Lineage
    `36298bd5…`; probe ABI v11 chạy lại trên ảnh thật qua `qeaf-run`
    headless: tất cả check pass (`V11-OPEN 1`, `V11-WRITE 1920`,
    `V11-CAP-OPEN 1`, `V11-READ 320`, `V11-VOL-GET 60`, `V11-ROUTE 0`,
    `V11-STATUS mock=0 card=1 ...`), state volume được backup/restore sau
    test; PCM sau đó `closed`. Lưu ý nhỏ: `STATUS` gọi ngay sau khi đóng
    capture có thể còn `capture=1` ~một period ALSA cho tới khi thread daemon
    thoát; app mở lại ngay nên chấp nhận `ERR -9 busy` và retry.
