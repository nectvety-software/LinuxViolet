# Ringtone / alarm control library (`org.novalinux.alert`)

`.vqe` component `org.novalinux.alert` (`tools/ui-kit/nova-alert.h/.c`,
archive `libnova-alert.a`) gives apps independent control of the **Ring/
Notification** and **Alarm** audio channels. It complements the central
volume state `org.novalinux.volume`: ring/alarm have their own ALSA PCMs and
softvol controls, so their levels and playback never change Media volume.

## Independent audio paths

`/etc/asound.conf` defines three ALSA softvol PCMs over the shared `dmixa`
dmix slave (speaker/wired hardware path):

| Stream | PCM | Softvol control | Used by |
|---|---|---|---|
| Media | `default` | `SoftMaster` | Music, Video, Browser, games |
| Ring/Notification | `ring` | `RingMaster` | `org.novalinux.alert` (`NV_ALERT_RING`) |
| Alarm | `alarm` | `AlarmMaster` | `org.novalinux.alert` (`NV_ALERT_ALARM`) |

The WCD937x headphone PA (`HPHL/HPHR Volume`) is kept at fixed headroom `16`
by `audio-route`/`volume-set`, so per-stream loudness is controlled solely by
the independent softvol masters. `volume-set ring N` / `volume-set alarm N`
set `RingMaster` / `AlarmMaster` (creating the control with a silent raw open
if it does not exist yet); `volume-set media N` sets `SoftMaster`; `volume-set`
with no arguments restores all three from the central state at boot.
`volume-set call N` keeps the voice-gain attempt plus `SoftMaster` fallback
while a call is active. This card rejects `Voice/Voip Rx Gain` writes
(`range 0->-1`), which is why the call helper still has a master fallback.

## API (`nova-alert.h`)

```c
#include "nova-alert.h"

/* Play: built-in tone or saved selection when path == NULL. */
nv_alert_play(NV_ALERT_RING, NULL, 1);          /* saved/default, loop */
nv_alert_play(NV_ALERT_ALARM, "/opt/media/alarm.wav", 1);
nv_alert_play_tone(NV_ALERT_RING, NV_ALERT_TONE_NOTIFY, 0);
nv_alert_play_tone(NV_ALERT_ALARM, NV_ALERT_TONE_URGENT, 1);

/* App event/timer loop: call every 50-100 ms. */
nv_alert_tick();                 /* reaps, loops, stops ring on DND */
unsigned mask = nv_alert_active_mask();
if (nv_alert_is_playing(NV_ALERT_ALARM)) { /* draw ringing UI */ }

/* Independent volume controls (do not change CC selected stream). */
nv_alert_set_volume(NV_ALERT_RING, 70);
nv_alert_set_volume(NV_ALERT_ALARM, 90);
int ring = nv_alert_get_volume(NV_ALERT_RING);
int alarm = nv_alert_get_volume(NV_ALERT_ALARM);

/* Persist default sound per kind: "tone:1".."tone:4" or .wav/.mp3 path. */
nv_alert_set_sound(NV_ALERT_RING, "tone:2");
nv_alert_set_sound(NV_ALERT_ALARM, "/opt/media/alarm.mp3");
char spec[64];
nv_alert_get_sound(NV_ALERT_ALARM, spec, sizeof(spec));

nv_alert_stop(NV_ALERT_RING);
nv_alert_stop_all();
```

### Return codes

- `NV_ALERT_OK` (0)
- `NV_ALERT_ERR_ARG` (-1): bad kind/tone/path
- `NV_ALERT_ERR_DND` (-2): ring playback blocked because DND is enabled
- `NV_ALERT_ERR_SPAWN` (-3): child/player or WAV generation failed
- `NV_ALERT_ERR_UNSUPPORTED` (-4): not `.wav` / `.mp3`
- `NV_ALERT_ERR_UNAVAILABLE` (-5): `aplay` / `mpg123` missing

### Built-in tones

Tones are synthesized as 44.1 kHz 16-bit stereo WAV files cached atomically in
`/tmp/nova-alert-tone-<tone>.wav` (override dir with `NV_ALERT_TMP_DIR`):

| Tone | Character | Loop length |
|---|---|---|
| `NV_ALERT_TONE_CHIME` (1, ring default) | ascending C5/E5/G5/C6 chime | 2400 ms |
| `NV_ALERT_TONE_NOTIFY` (2) | two short notification beeps | 820 ms |
| `NV_ALERT_TONE_ALARM` (3, alarm default) | alternating 880/660 Hz pulses | 1600 ms |
| `NV_ALERT_TONE_URGENT` (4) | fast 1046/880 Hz pulses | 1200 ms |

External files: `.wav` plays through `/usr/bin/aplay -q -D ring|alarm`;
`.mp3` plays through `/usr/bin/mpg123 -q -o alsa -a ring|alarm`.

### Rules and integration

- **DND**: `nv_alert_play()` returns `NV_ALERT_ERR_DND` for Ring when
  central DND is on. `nv_alert_tick()` stops an already playing ring
  when DND is enabled. Alarm ignores DND.
- **Mute**: central mute zeroes Media/Ring/Call (not Alarm); `RingMaster`
  becomes 0, so a muted ring runs silently. Alarm stays audible.
- **Volume**: `nv_alert_set_volume()` uses `nv_vol_set_stream_volume()`:
  it keeps the Control Center `selected` stream, respects mute/DND (a muted
  ring stores the preset in `mute_prev` and stays silent; a DND ring stores
  it in `dnd_prev_ring`; alarm is never muted), updates central `seq`, and
  applies only that stream's mixer control. Hardware volume keys/HUD route
  to Ring/Alarm while the alert is playing because the library holds the
  corresponding active marker (`/opt/state/volume_active_<stream>.<pid>`).
- **Persistence**: default sound specs live in `/opt/state/alert_ring_sound`
  and `/opt/state/alert_alarm_sound`. If a saved external file disappears,
  playback falls back to the built-in default tone so alarms still ring.
- **Child processes**: each kind has one slot; starting the same kind
  replaces the previous playback; ring and alarm can play independently at
  the same time. `nv_alert_tick()` must be called periodically to reap
  finished children, restart looping sounds and enforce DND.

## Packaging / VQEAFEngine

`tools/vqe-os/vqe_os.py` packs `novalinux-alert-0.1.0.vqe`
(`org.novalinux.alert`, depends on `org.novalinux.volume`) into the
`org.novalinux.osui` bundle. Rootfs builds resolve it into
`libnova-alert.a`, link it in the OS C-app group, install the package under
`/usr/share/vqe/`, and mirror it into
`VQEAFEngine/libs/novalinux-osui/vqe/`. The simulator copies `nova-alert.h`
for API reference. Consumers need `-lm` for the tone generator.

## Test hooks

Environment overrides used by host/device tests: `NV_ALERT_APLAY`,
`NV_ALERT_MPG123`, `NV_ALERT_PCM_RING`, `NV_ALERT_PCM_ALARM`,
`NV_ALERT_TMP_DIR`, and `NV_VOLUME_STATE_DIR` / `NV_VOLUME_SET_BIN` for the
central state.
