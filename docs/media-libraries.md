# Thư viện media trên LinuxViolet

Thư viện C dùng chung cho app native:

| Header | Implementation | Backend |
|---|---|---|
| `tools/media/nova-music-player.h` | `nova-music-player.c` | mpg123 remote (MP3), aplay PCM (WAV) |

App UI đang dùng:

- **`/usr/bin/nova-music-player`** — Rust (`tools/media-rs/crates/nova-music-player`,
  thư viện `nova-media`), giao diện YouTube Music-style, cover/fallback màu,
  Material Icons; mở từ Files khi chạm file nhạc.
- **`/usr/bin/nova-music`** — C (`tools/music/main.c`), app thư viện
  `/opt/music`: thư viện kiểu YouTube Music + màn hình now-playing full-bleed,
  mini player, shuffle/repeat, elapsed time; backend `mpg123`/`aplay` như
  trước. Chưa đọc cover ID3 (dùng màu hash + bìa note).
- **`/usr/bin/nova-video`** — Rust native (`tools/media-rs/crates/nova-video`,
  `nova-media` + FFmpeg 9 dlopen trong `/opt/ffmpeg/lib`, wrapper musl-dynamic
  `/usr/bin/nova-video` → `/usr/bin/nova-video-bin`), dùng thư viện mô hình
  điều khiển `vqeafengine-plyr-0.1.0.vqe` (vendor `plyr.rs`); xem mục Video.
- **`/usr/bin/nova-gallery`** — C (`tools/gallery/main.c`), giao diện Google
  Photos-style cho ảnh/screenshot (không phải media player).

`build/make_rootfs.sh` build các binary này. Font `MaterialIcons.ttf` được
cài vào `/usr/share/fonts/` và dùng qua `nv_icon()` trong `nova-ui`.

## Music

- Playlist, play/pause/resume/stop/next/prev/seek, vị trí/duration, repeat,
  volume (WAV tức thời; MP3 áp dụng lần start kế tiếp).
- MP3: `mpg123 -R -q -f <scale>`, gửi `LOAD`/`PAUSE`/`JUMP`; đọc `@F`
  (vị trí + duration), `@P` (trạng thái), `@I ID3v2.title`.
- WAV: parse RIFF, chỉ PCM 16-bit 1–2 kênh; stream vào `aplay -t raw`;
  seek bằng restart tại byte offset; volume nhân mẫu S16.
- Lỗi backend ghi vào `/tmp/nova-music-child.log` (stderr của child) và
  `nv_music_error()`.

Đo trên máy:

```text
WAV tone.wav: PCM card0 state RUNNING, pause -> state 2, resume -> state 1,
              kết thúc pos=3000 dur=3000
MP3 sample.mp3: state=1 pos=1800 dur=3190, pause/resume OK
```

Test host không cần card: `sh tools/media/test-music-player.sh` (fake
`mpg123`/`aplay`, 27 check).

### App C `nova-music` — định dạng hỗ trợ (2026-12-23)

`/usr/bin/nova-music` giải mã **trong tiến trình** rồi stream PCM S16 vào
`aplay -D mediaplay` (gain Media áp cho từng khối), nên không cần binary
giải mã ngoài — ảnh native vốn **không có `mpg123`**, đó là lý do MP3 từng
báo "không hỗ trợ".

| Container | Bộ giải mã | Ghi chú |
|---|---|---|
| WAV | tự viết (`tools/music/decode.c`) | PCM 8/16/24/32-bit, IEEE float 32-bit, 1–8 kênh |
| MP3 / MP2 | minimp3 (vendor, public domain) | giải mã trong tiến trình |
| FLAC | dr_flac (vendor, public domain/MIT-0) | streaming |
| Ogg Vorbis (`.ogg`, `.oga`) | stb_vorbis (vendor, public domain) | streaming |

- Chưa hỗ trợ: `.m4a`, `.aac`, `.wma`, `.opus` (cần bộ giải mã AAC/Opus +
  container Ogg-Opus mà ảnh chưa có); Files không còn liệt kê các đuôi này là
  "phát được".
- Pause/stop dựa trên process group của tiến trình phát (SIGSTOP/SIGCONT) nên
  giữ nguyên cho mọi định dạng.
- Chẩn đoán không cần màn hình/ALSA: `nova-music --decode-test <tệp>` in
  `DEC rc=0 fmt=<1..4> frames=<n> ch=<n> rate=<n>`.
- Mở từ Files: Files gọi `nova-music <đường dẫn>` (không còn gọi
  `nova-music-player`), app phát ngay tệp đó.
- Test host: `bash tools/music/test-decode-host.sh` (WAV 8/16/24/32f + FLAC/Ogg/
  MP3 khi đặt `NV_TEST_FLAC/NV_TEST_OGG/NV_TEST_MP3`).

## Video

- **Ứng dụng phát video cục bộ `/usr/bin/nova-video`** là binary Rust native
  (`tools/media-rs/crates/nova-video`, `nova-media`), wrapper shell
  `/usr/bin/nova-video` đặt `LD_LIBRARY_PATH=/opt/ffmpeg/lib` (và
  `NOVA_FFMPEG_LIBDIR`) rồi exec
  `/usr/bin/nova-video-bin` (musl-dynamic), dlopen FFmpeg 9:
  `libavformat.so.63`, `libavcodec.so.63`, `libavutil.so.61`,
  `libswresample.so.7` (không có `libswscale`; chuyển màu tự làm trong
  `nova-media::convert`).
- **Luồng giải mã/âm thanh** (`crates/nova-media/src/player.rs`):
  - Decode thread FFmpeg mặc định **3 frame thread** (`NOVA_VIDEO_THREADS=1..4`
    để debug); audio resample stereo s16 qua swresample ra `aplay -D default`
    (cùng đường âm thanh/HUD âm lượng của OS).
  - Kênh video bounded 6 slot theo epoch; `poll_frame()` FIFO không xả bỏ frame
    tương lai; khi kênh đầy decode thread giữ frame và vẫn poll seek/stop;
    pause dừng decode trước, seek khi pause giải mã đúng 1 frame preview và
    giữ aplay ở trạng thái dừng; hết video giữ decoder sống chờ replay/seek.
- **Nhịp phát trong UI** (`crates/nova-video/src/main.rs`):
  - Queue cục bộ 6 frame; chọn frame mới nhất đã đến hạn theo đồng hồ wallclock
    (neo tại pts frame đầu và reset khi pause/resume/seek/đổi tốc độ), lead
    15 ms, drop frame trễ; ngủ tới deadline frame kế tiếp (tối đa 16 ms cho
    phản hồi cảm ứng).
  - Chỉ convert lại RGB khi frame/zoom/pan đổi (`video_dirty`), cache RGB và
    rect đích; chỉ `draw`/present khi có frame mới hoặc chrome/timer đổi
    (thanh tua cập nhật 100 ms khi đang hiện, tự ẩn sau 3 s).
- **Chuyển YUV→RGB** (`crates/nova-media/src/convert.rs`):
  - Fast path fixed-point LUT cho `YUV420P`/`YUVJ420P`/`NV12`/`NV21`
    (rotation 0): bilinear luma; chroma nearest khi fit/downscale và bilinear
    khi zoom >1.25×; x-map luma/chroma dựng theo view; output Vec dùng lại
    không zero-fill; frame lớn chia hàng động (chunk 8 hàng) cho 4 worker
    (`available_parallelism().saturating_sub(2)`).
  - Fallback float bilinear cho packed RGB/YUYV/UYVY/10-bit/rotation
    90/180/270. `vui_blit` (`tools/media-rs/native/vui.c`) có fast path
    copy thẳng framebuffer khi `sw==w && sh==h` (RGB888→XRGB8888/RGB565).
- **Thư viện `vqeafengine-plyr-0.1.0.vqe`**:
  - Gói VQE `org.vqeafengine.plyr` (sha256
    `6222f1c44b1466f5fa71e75c08f6ec4211232cdf788433402622c51719dfd900`)
    là **model/state machine** port từ Plyrio (không decode/render video):
    media type, 12 controls bitmask, subtitles/quality, transport
    play/pause/stop/seek/forward/rewind/loop/speed, controls visibility,
    event queue và `format_time`.
  - Vendor nguyên văn `src/plyr.rs` (sha256
    `345f4cb651e46e2804a59d4cdc5f706b9da575c4946ba73bb7aaebe196bc1c44`)
    vào `crates/nova-video/src/plyr.rs` (giữ GPL-3.0 header gốc); `main.rs`
    khởi tạo `Player::new()/initialize("video")/ready()/set_duration/play`,
    đồng bộ play/pause/seek/speed/controls visible/position/ended/fail và đọc
    `next_event()` mỗi vòng. Decode/render vẫn do FFmpeg + nova-ui native đảm
    nhận.
- **UI/touch**: chạm bật/tắt chrome, double-tap trái/phải ±10 s, thanh seek,
  nút tốc độ 0.5×–2×, pinch zoom/pan (bilinear khi zoom), Back thoát, Home/
  Recents/Control suspend/resume giữ vị trí và media session.
- **Đo trên máy** (video mẫu `/opt/0testvideo/test.mp4`, 1280×720 30 fps
  40,9 s H.264+AAC, cửa sổ đích fit 1080×608):
  - Trước tối ưu: **3.6 fps**, convert **233 ms/frame**, vẽ ~196 ms/frame,
    aplay underrun ~250 ms lặp lại.
  - Headless decode+convert toàn bộ 1227 frame (`examples/pipeline_bench`,
    chạy trên thiết bị): decoder thread 1/2/3/4 →
    decode 15,27 / 4,78 / 2,01 / 1,86 ms; convert 6,54 / 7,10 / 7,64 /
    8,05 ms; combined 22,95 / 13,05 / **10,84** / 11,11 ms (tiềm năng
    43,6 / 76,6 / **92,2** / 90,0 fps) → chọn mặc định 3 decoder thread.
  - UI thật (binary cuối `852c0172…`/bản đo `7d609ccf…`, cùng đường phát):
    5,06 s đầu → `fps_1s=29.99`, `fps_avg=29.43`, `presented=149`,
    **`drops=0`**, `conv_avg=8.79 ms`, `draw_avg=25.53 ms` (gồm chờ vblank
    60 Hz), không còn underrun aplay (trước đây lặp lại ~250 ms). Tương tác:
    pause → `state=2` đứng vị trí; resume → `fps_1s=29.99`, `drops=0`; seek
    khi pause đổi đúng vị trí (`pos_ms=20776`, resume phát tiếp từ 20.8 s);
    seek gần cuối → `state=0`, `pos_ms=40900`; chạm giữa replay → `state=1`,
    `pos_ms≈800`; đổi tốc độ → aplay giữ `Rate 44100 Hz` (công thức
    `out_rate = native × 100/speed`).
  - Hạn chế: chưa xác nhận ảnh preview tức thời khi seek lúc pause (phải giải
    mã từ keyframe trước tới frame đích); ở tốc độ >1× kèm thanh điều khiển
    hiện có thể bỏ frame do trần page-flip 60 Hz + vẽ chrome (1× đạt 0 drops);
    video rotation 90/270/packed/10-bit dùng fallback float chậm hơn.

## Test

```sh
sh tools/media/test-music-player.sh
sh tools/media/test-video-player.sh     # backend HTML5 legacy
# máy thật:
/opt/music-probe /opt/music/sample.mp3 4
/usr/bin/nova-video /opt/storage/Videos/<video>.mp4
```
Benchmark chuyển màu/giải mã trên thiết bị (build musl qua zig cc):
`cargo build --release --target aarch64-unknown-linux-musl -p nova-media
--example convert_bench` và `--example pipeline_bench`, rồi chạy
`LD_LIBRARY_PATH=/opt/ffmpeg/lib /tmp/pipeline_bench <video>`.

## Giới hạn

- MP3/WAV only; FLAC/OGG/M4A chưa có backend.
- MP3 volume không đổi được giữa track.
- WAV pause dùng SIGSTOP nên có thể underrun nhỏ khi resume.
- Video cục bộ là binary Rust native; FFmpeg 9 dlopen từ `/opt/ffmpeg/lib`.
  Fast path YUV hiện tối ưu rotation 0; video quay dọc có rotation 90/270 dùng
  fallback float chậm hơn. Chưa có hardware decode/VAAPI; software decode 1080p
  phụ thuộc CPU (720p đã đạt 30 fps mượt).
- QEAPP ABI v7/v8 không có audio: thư viện QEAF tương ứng chỉ là QVF video
  và model/UI music (xem `VQEAFEngine/docs/MEDIA_LIBRARIES.md`).
