# Thư viện media trên LinuxViolet

Hai thư viện C dùng chung cho app native:

| Header | Implementation | Backend |
|---|---|---|
| `tools/media/nova-music-player.h` | `nova-music-player.c` | mpg123 remote (MP3), aplay PCM (WAV) |
| `tools/media/nova-video-player.h` | `nova-video-player.c` | Chromium trong `/opt/chromeroot` |

App UI đang dùng:

- **`/usr/bin/nova-music-player`** — Rust (`tools/media-rs/crates/nova-music-player`,
  thư viện `nova-media`), giao diện YouTube Music-style, cover/fallback màu,
  Material Icons; mở từ Files khi chạm file nhạc.
- **`/usr/bin/nova-music`** — C (`tools/music/main.c`), app thư viện
  `/opt/music`: thư viện kiểu YouTube Music + màn hình now-playing full-bleed,
  mini player, shuffle/repeat, elapsed time; backend `mpg123`/`aplay` như
  trước. Chưa đọc cover ID3 (dùng màu hash + bìa note).
- **`/usr/bin/nova-video`** — phát MP4/WebM qua Chromium (`tools/media-rs`
  `nova-video` + wrapper/source C hiện hành).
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

## Video

- Tạo page HTML5 tại `/opt/state/nova-video/page-<pid>.html`.
- Media được **hard-link** vào `/opt/state/nova-video/media.<ext>`: Chromium
  chroot chỉ bind `/opt/state`, nên file trong `/opt/music` không tồn tại với
  browser. Cùng ext4 nên hardlink không tốn dung lượng.
- Chạy `nova-browser` với `NOVA_APP_MODE=youtube` (không chrome trình duyệt,
  có bottom bar native) và `NOVA_URL=file://...`.
- Chromium cần `--allow-file-access-from-files` cho media file; flag này đã
  thêm trong `browser-engine` (`chromium_cmd`).
- Hỗ trợ MP4/H.264+AAC và WebM/VP9+Opus (đo thực tế), không DRM.

Đo trên máy với `sample.mp4` 1920×1080:

```text
href=file:///opt/state/nova-video/page-2016.html
err=null readyState=4 duration=5.758549
currentTime chạy tới 5.758549 (hết clip), videoWidth=1920 videoHeight=1080
```

Ảnh chụp màn hình: `tmp/video_shot.png` (ảnh đang phát, letterbox, bottom
bar Back/Home/Reload).

## Test

```sh
sh tools/media/test-music-player.sh
sh tools/media/test-video-player.sh
# máy thật:
/opt/music-probe /opt/music/sample.mp3 4
/usr/bin/nova-video /opt/music/sample.mp4
```

## Giới hạn

- MP3/WAV only; FLAC/OGG/M4A chưa có backend.
- MP3 volume không đổi được giữa track.
- WAV pause dùng SIGSTOP nên có thể underrun nhỏ khi resume.
- Video là app fullscreen qua Chromium, không phải surface nhúng; không chạy
  đồng thời với browser khác (cùng CDP 9222/profile). 1080p software decode
  nặng; 360p/720p an toàn hơn.
- QEAPP ABI v7/v8 không có audio: thư viện QEAF tương ứng chỉ là QVF video
  và model/UI music (xem `VQEAFEngine/docs/MEDIA_LIBRARIES.md`).
