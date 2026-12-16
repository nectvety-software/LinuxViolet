# YouTube app (Chromium-backed)

NovaLinux does not have a native YouTube stream stack: no yt-dlp, Python,
ffmpeg CLI, hardware video decoder or Widevine. It does have a real Chromium
engine in `/opt/chromeroot`, controlled by `nova-browser` over CDP, with an
ALSA path and working Wi-Fi/TLS.

> Ảnh OS đầy đủ mới nhất (Browser Vivaldi-style + download manager, Gallery,
> Music, ABI v8) và hash hiện hành nằm ở [../CHANGELOG.md](../CHANGELOG.md).
> Các hash YouTube bên dưới là mốc build 2026-12-15.

The YouTube app is therefore a **dedicated YouTube mode of the Chromium-backed
browser**, not a stream extractor and not a QEAPP:

- fixed start URL `https://m.youtube.com/`;
- one tab, no browser toolbar/tab bar/omnibox;
- native bottom bar with Back / Home / Reload icons;
- the normal browser session file is not modified; Chromium cookies/profile are
  shared, so a Google login persists;
- YouTube’s own mobile web UI handles home, search, subscriptions and playback.

## Files

| File | Role |
|---|---|
| `rootfs-overlay/usr/bin/nova-youtube` | wrapper: exports `NOVA_URL` + `NOVA_APP_MODE=youtube`, execs `/usr/bin/nova-browser` |
| `tools/browser-rs/crates/nova-browser/src/main.rs` | app-mode render/tap/debug path |
| `tools/browser-rs/crates/nova-browser/src/app.rs` | fixed app URL, no session writes, no desktop override, one-shot navigation-history reset |
| `tools/browser-rs/crates/nova-browser/src/views.rs` | native bottom bar / hit testing |
| `tools/shell/shell_core.c` | built-in YouTube tile, launch mapping, `NOVA_SHELL_JOB` for suspend/resume |
| `tools/shell-vq/screens_chrome.c` | YouTube red tint |
| `tools/shell/shell_icons.c` | existing `youtube` → `video` glyph mapping |

## App-mode behavior (verified on device, 2026-12-15)

| Action | Result |
|---|---|
| launch tile | `NOVA_APP_MODE=youtube`, `NOVA_URL=https://m.youtube.com/`, `NOVA_SHELL_JOB=1`; one tab |
| initial history | `Page.resetNavigationHistory` drops the seed `about:blank`; `history.length=1` at home |
| Back at home | no-op; never leaves YouTube for a blank page |
| Back on a watch page | returns to the previous YouTube page (`history.length=2` → home) |
| Home | navigates to `https://m.youtube.com/` |
| Reload | `Page.reload`; `loading=1` observed immediately |
| OS Home gesture (`swipe home`) | browser writes `after_app`, releases DRM and stops (`stat=T`) |
| resume from tile | same PID, same URL/history, engine re-initialises |

The sequence `home → watch v=dQw4w9WgXcQ → Back → home` passed with
`video.readyState=4`, `paused=false`, `640x360` and `currentTime` advancing.
A Shorts page measured `currentTime` 38.91 → 46.95 over five seconds.

## Playback evidence

On the device, with the existing browser and Wi-Fi:

```text
url=https://m.youtube.com/watch?v=jNQXAC9IVRw
title=YouTube
video: readyState=4, currentTime advancing, 640x360, paused=false
/proc/asound/card0/pcm0p/sub0/status: state RUNNING
two frame.ppm captures differ
```

That proves normal YouTube mobile video and the ALSA path work at 360p.
1080p and long-soak performance are not claimed.

Re-measured on the app-mode build (same device, Chromium 158):

```text
state: screen=page tabs=1 fs=0 engine=ok url=https://m.youtube.com/
watch dQw4w9WgXcQ: readyState=4, t=6.16, paused=false, 640x360
Shorts: t=38.91 -> 46.95 over 5 s
history at home=1, at watch=2; Back -> home; Reload -> loading=1
suspend: nova-browser stat=T; resume: same PID, url/history preserved
```

The screenshot check also confirms there is no browser toolbar, omnibox or tab
strip: the page fills the 1080×2100 content area and only the native
Back/Home/Reload bar (plus the system status bar) is drawn.

## Build

```sh
cd /mnt/d/os-system/LinuxViolet/tools/browser-rs
sh scripts/build.sh

cd /mnt/d/os-system/LinuxViolet
bash build/make_rootfs.sh
bash build/build_boot.sh
```

`make_rootfs.sh` installs the wrapper and the Rust browser. `build_boot.sh`
writes `/root/build/out/boot-novalinux.img` (stage a copy under `out/`).

## Built images (2026-12-15)

| Image | Size (bytes) | SHA-256 |
|---|---|---|
| `out/boot-novalinux.youtube.img` | 45,379,584 | `023ed3d19c82a76bca0bb64e663cd01b3407251c5b3f8c9d2c395aaa615f780c` |
| `out/recovery-novalinux.youtube.img` | 24,584,192 | `d3f044481b8018c42c30e71c37337b5765fc097d8405521598a425a570e7444e` |

The boot image contains a verified initramfs: `nova-youtube` is mode `0755`,
`nova-browser` is the YouTube-mode build (SHA-256
`6b6ec0e5b41d9d618aa592153e6e654cf5d446bdd02873f00b0ed0e89508c546`), and
`/etc/shadow` has a `root:$6$...` hash for the documented password. The
recovery initramfs passes `gzip -t` and pins the boot hash in
`/etc/recovery.conf` (`NOVA_BOOT_SHA=023ed3d1...`); rebuild recovery after any
boot rebuild or its UI will refuse the new boot image.


## Limitations

- Web client, not a native InnerTube/yt-dlp client: no download/offline mode.
- Chromium runs headless, `--disable-gpu`, no hardware decode; 1080p may be
  unusable. Choose 360p/720p in YouTube.
- No Widevine/DRM: YouTube Movies/TV and premium DRM content are blocked.
- Audio: wired-headphone route verified. Internal TAS2563 speaker is
  unverified; Bluetooth A2DP is blocked.
- Wi-Fi is WPA2/open only; RNDIS alone has no Internet.
- Security: Chromium runs as root with `--no-sandbox`; CDP is localhost-only
  but unauthenticated.
- A QEAPP `.qeapp` cannot implement this: ABI v6/v7 has no socket/HTTP/exec or
  video surface. This must remain a system app.
