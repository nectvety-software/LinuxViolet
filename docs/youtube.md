# YouTube app (Chromium-backed)

NovaLinux does not have a native YouTube stream stack: no yt-dlp, Python,
ffmpeg CLI, hardware video decoder or Widevine. It does have a real Chromium
engine in `/opt/chromeroot`, controlled by `nova-browser` over CDP, with an
ALSA path and working Wi-Fi/TLS.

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
| `tools/browser-rs/crates/nova-browser/src/app.rs` | fixed app URL, no session writes, no desktop override |
| `tools/browser-rs/crates/nova-browser/src/views.rs` | native bottom bar / hit testing |
| `tools/shell/shell_core.c` | built-in YouTube tile and launch mapping |
| `tools/shell-vq/screens_chrome.c` | YouTube red tint |
| `tools/shell/shell_icons.c` | existing `youtube` → `video` glyph mapping |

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
| `out/boot-novalinux.youtube.img` | 45,035,520 | `5816fc9b46b2ce278b29d31b484b04898c3cec2586136355cbcd0ae6b68f58c3` |
| `out/recovery-novalinux.youtube.img` | 24,584,192 | `bebe5d2b1fb8aa7088dd10012d023c447635f70ffb95ac20988f58ee56892275` |

Both images contain a verified initramfs: `nova-youtube` is mode `0755`,
`nova-browser` is the YouTube-mode build (SHA-256
`c1942ce4d00c25fac068ba481732defd3109eb4140e54e41182c2009a0c5f6d1`), and
`/etc/shadow` has a `root:$6$...` hash for the documented password. The
recovery image pins the boot hash in `/etc/recovery.conf`
(`NOVA_BOOT_SHA=5816fc9b...`); rebuild recovery after any boot rebuild or its
UI will refuse the new boot image.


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
