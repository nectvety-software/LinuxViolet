# Media playback volume (`org.novalinux.media-volume`)

`.vqe` component `org.novalinux.media-volume` (`tools/ui-kit/nova-media-volume.h/.c`,
archive `libnova-media-volume.a`) is the dedicated Media volume library for
Music and Video. It fixes live volume changes while a track/video is playing:

- reads/writes the central Media stream (`org.novalinux.volume`,
  `NV_VOL_STREAM_MEDIA`) and applies `volume-set media` so the browser and
  other default-PCM apps stay in sync;
- holds the Media activity marker (`/opt/state/volume_active_media.<pid>`)
  while a player is active, so hardware keys, HUD and Control Center target
  **Media** instead of Ring/Notification;
- scales interleaved S16 PCM in software with a short click-free ramp from
  the live central Media level (`nv_mvol_process_s16`).

## Why a separate library

Before this component:

- the C `nova-music` app did not mark Media active, so volume keys routed to
  **Ring/Notification** by default and changed `RingMaster` while music kept
  playing at the old `SoftMaster` level;
- MP3 playback in the Rust player fixed mpg123's scalefactor at spawn
  (`-f <scale>`), so changing volume during a track either did not apply or
  only took effect on the next track;
- WAV and video relied only on ALSA's `SoftMaster` softvol (dB mapping), and
  no PCM gain was applied in the player pipeline.

The new library moves music/video gain into the playback path itself. Native
players open the ALSA PCM **`mediaplay`** (`plug -> dmixa`, bypassing the
`SoftMaster` softvol) and scale every PCM chunk using the live Media level.
`volume-set media N` still updates `SoftMaster` for Chromium/default-PCM apps,
so all controllers and app types see the same central Media state.

## API (`nova-media-volume.h`)

```c
#include "nova-media-volume.h"

int  nv_mvol_level(void);               /* central Media level 0..100 */
int  nv_mvol_set_level(int level);      /* central set + apply mixer */
int  nv_mvol_adjust(int delta);
void nv_mvol_set_active(int active);    /* Media activity marker */
int  nv_mvol_is_active(void);
const char *nv_mvol_pcm_device(void);   /* "mediaplay" or $NOVA_MEDIA_PCM */

int  nv_mvol_gain_q15_from_level(int level);
int  nv_mvol_gain_q15(void);            /* current target gain, Q15 0..32768 */
void nv_mvol_reset(void);               /* new track/stream */
void nv_mvol_process_s16(int16_t *samples, size_t frames, int channels);
void nv_mvol_apply_level_s16(int16_t *samples, size_t frames, int channels,
                             int level);
```

- `nv_mvol_process_s16()` reads the central Media level per buffer, linearly
  ramps the gain across the buffer (click-free; unity fast path and zero fast
  path), and clamps samples to S16. The ramp state is per process/audio
  thread; call `nv_mvol_reset()` at track/stream start.
- `nv_mvol_level()` returns 0 while globally muted; Do-not-disturb affects
  Ring only, and Alarm/Call have their own controls.

## Integration

- **Rust Music** (`nova-media` + `nova-music-player`): installs a hook via
  `nova_media::set_audio_processor()` that calls
  `browser_ui::media_volume_process_s16()` (C bridge to this library).
  - MP3 uses `mpg123 -R -q -o alsa -a mediaplay`; `MusicPlayer::set_volume()`
    sends mpg123 remote `VOLUME <percent>` immediately, and the player loop
    feeds every central Media level change to it.
  - WAV streams raw S16 through `aplay -D mediaplay`; the writer runs each
    chunk through the audio hook; `vol_flag` remains a fallback for standalone
    builds without the hook.
  - Player slider sets the central level, updates the library gain, and calls
    `player.set_volume()` so an in-progress MP3 changes immediately.
- **Rust Video** (`nova-media/src/player.rs` + `nova-video`): `aplay -D
  mediaplay` receives resampled stereo S16; each chunk goes through the
  process hook before the write. Media activity is set/released with
  `browser_ui::media_volume_set_active()`. Hardware keys or HUD changes are
  heard on the next chunk (smooth ramp).
- **C `nova-music`** (`tools/music/main.c`):
  - WAV: the player child parses RIFF/WAV (PCM 16-bit, 1–2 ch), spawns
    `aplay -q -D mediaplay -t raw ...` and pumps frame chunks through
    `nv_mvol_process_s16()` live.
  - MP3: `mpg123 -R -q -o alsa -a mediaplay`; the parent sends
    `VOLUME <level>` on every Media level change and `LOAD <path>`.
  - Calls `nv_mvol_set_active(1)` while playing/paused and releases on
    stop/EOF/exit; calls `nv_volume_tick()` in its loop so hold-repeat and
    HUD auto-hide work.

## ALSA configuration

`/etc/asound.conf` adds:

```
pcm.mediaplay {
    type plug
    slave.pcm "dmixa"
}
```

`default` remains `plug -> softvol (SoftMaster) -> dmixa` for Chromium and
other default clients. `mediaplay` goes straight to `dmixa`, so the software
gain is linear and independent of SoftMaster's -51..0 dB curve. `mpg123` and
`aplay` can both select `mediaplay` by name.

## Build / packaging

- `vqe_os.py` packs `novalinux-media-volume-0.1.0.vqe`
  (`org.novalinux.media-volume`, dependency `org.novalinux.volume`) into
  `org.novalinux.osui`.
- `make_rootfs.sh` links `libnova-media-volume.a`; `browser-ui/build.rs`
  extracts it into `libvui.a`; `qeaf/build.sh` links it too; the package is
  installed in `/usr/share/vqe/` and mirrored into VQEAFEngine
  (`libs/novalinux-osui/vqe/` + simulator header `nova-media-volume.h`).
- Test hook: `NV_VOLUME_STATE_DIR`/`NV_VOLUME_SET_BIN` for state and
  `NOVA_MEDIA_PCM` to override the PCM device.
