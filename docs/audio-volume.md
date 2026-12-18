# Central audio / volume state

NovaLinux routes every volume controller through one shared state component,
`.vqe` package `org.novalinux.volume` (`tools/ui-kit/nova-volume.h/.c`,
archive `libnova-volume.a`).

## Streams

| ID | Stream | Used for | Persisted level |
|----|--------|----------|-----------------|
| 0 | `media` | Music, video, games | `/opt/state/volume` |
| 1 | `ring` | Ringtone and notifications | `/opt/state/volume_ring` |
| 2 | `alarm` | Alarms | `/opt/state/volume_alarm` |
| 3 | `call` | Voice/VoIP call | `/opt/state/volume_call` |

The canonical file is `/opt/state/volume_state`:

```
seq=12
media=61
ring=50
alarm=50
call=61
selected=0
muted=0
dnd=0
```

`seq` is bumped on every level/selection/mute/DND change and acts as the
shared update event; each process compares it in `nv_volume_tick()` (and the
shell reacts to redraw the Control Center slider). Legacy per-stream files
are mirrored before the state file on every commit and imported when an old
helper changes them. All updates are clamped to `0..100` and serialized with
`/opt/state/volume.lock`.

## Controllers

- **Physical / headset keys**: `nova-ui.c` evdev handling (`nv_poll` intercepts
  `KEY_VOLUMEUP`/`KEY_VOLUMEDOWN`, evdev codes 114/115) calls `nv_volume_key()`:
  step `+/-10`, hold repeat after 400 ms every 80 ms, hardware apply on
  release. The same handler runs for wired and Bluetooth headset keys that
  emit standard volume key events.
- **Stream routing**: `nv_vol_route_stream()` prioritizes Call while
  `/opt/state/call_active` exists, then Alarm, Ring, Media activity markers
  (`/opt/state/volume_active_<stream>.<pid>`), otherwise Ring/Notification on
  the normal screen. The expanded HUD and Control Center override the target
  with the selected stream.
- **HUD**: `nova-ui.c` draws a floating Material-style volume control with
  Google Material Icons (`/usr/share/fonts/MaterialIcons.ttf`): the collapsed
  vertical slider popup has a round stream badge (`music_note`/`notifications`/
  `alarm`/`phone_in_talk`), track + thumb, live percentage, `tune` expand icon
  and a round `volume_off` mute button; tapping expands the four-stream Volume
  Dialog with a `graphic_eq` header, per-stream icon badges, and Material
  icon buttons for `volume_off` (Im lặng) and `do_not_disturb_on` (Không làm
  phiền). `nv_present()` paints it over every app; `nv_poll()` consumes its
  taps/drags. Slider drags persist immediately and apply the mixer on release.
- **Control Center**: `screens_system.c` draws the slider for the selected
  stream plus four stream chips (Nhạc / Chuông / Báo thức / Gọi) wired to
  `A_VOL_MEDIA..A_VOL_CALL`. Dragging calls `nv_volume_set_stream_ex()`
  (central state + `volume-set`, without popping the separate HUD because the
  slider itself is the indicator); opening Control Center sets the key
  override to the selected stream, leaving clears it.
- **Apps**: `nv_volume_set_stream_ex(stream, level, flags)` /
  `nv_volume_set_active(stream, 1|0)` (also bridged through `browser-ui` as
  `volume_set_stream`/`volume_set_active`) update the same state and markers.
  Music/Video/Browser publish Media activity; QEAF runner holds Media while a
  game/app is foreground.

## Mixer / outputs

Each stream has its own mixer path over the shared `dmixa` dmix slave
(`/etc/asound.conf`): Media/Chromium -> `SoftMaster` on the default PCM;
native Music/Video -> PCM `mediaplay` (plug -> dmixa, bypassing SoftMaster)
with live software gain from `org.novalinux.media-volume`; Ring/Notification
-> `RingMaster` on PCM `ring`; Alarm -> `AlarmMaster` on PCM `alarm`. The
WCD937x headphone PA (`HPHL/HPHR Volume`) stays at fixed headroom 16 in
`audio-route`/`volume-set`, so per-stream volume is independent.

`nv_vol_apply(stream, level)` invokes `/usr/bin/volume-set <stream> <level>`:

- `media` -> `SoftMaster` (clamped 99), `ring` -> `RingMaster`, `alarm` ->
  `AlarmMaster`; ring/alarm helpers lazily create their softvol control with
  a silent raw open if needed.
- `call`: attempts `Voice Rx Gain` / `Voip Rx Gain` (`level*13/100`) and
  falls back to `SoftMaster` + fixed PA (the SM6150 card rejects voice/Rx
  writes, range `0->-1`).
- `volume-set` with no arguments restores media + ring + alarm from the
  central state (used by `audio-route` at boot).

`nv_vol_apply_all()` applies media, ring and alarm independently, and call
only while `/opt/state/call_active` is present. `nv_vol_set_level/adjust`
apply only the changed stream unless mute/DND changed multiple streams, in
which case they re-apply all. `nv_vol_set_stream_volume(stream, level,
apply)` is the preset/controller setter (used by `org.novalinux.alert`):
it preserves `selected`, stores a muted/DND ring preset in `mute_prev` /
`dnd_prev_ring` instead of unmuting, and applies only its own control.

`org.novalinux.alert` (`nova-alert.h/.c`, package `novalinux-alert`) builds
ringtone/notification and alarm playback on top of these two PCMs; see
[`audio-alert.md`](audio-alert.md). `org.novalinux.media-volume`
(`nova-media-volume.h/.c`) is the dedicated Music/Video live-gain library;
see [`media-volume.md`](media-volume.md).

Mute (`nv_vol_set_muted`) saves previous media/ring/call levels, zeroes those
three streams (alarm stays audible) and restores them on unmute. Do-not-disturb
(`nv_vol_set_dnd`) saves and zeroes the Ring/Notification stream. Adjusting a
muted stream up or adjusting Ring while DND is on clears that mute/DND state.

## Packaging

`tools/vqe-os/vqe_os.py pack` builds `novalinux-volume-0.1.0.vqe`
(`org.novalinux.volume`) and includes it in the `org.novalinux.osui` bundle;
`org.novalinux.ui` and `org.novalinux.alert` depend on it (and `nova-ui.h`
includes `nova-volume.h`). Rootfs builds resolve it into `libnova-volume.a`
and link it with every OS binary (shell, C apps, Browser Rust, Music/Video,
`qeaf-run`), alongside `libnova-alert.a`, and install the packages under
`/usr/share/vqe/`.
