---
name: NovaLinux UI
description: Work on the NovaLinux phone UI (launcher, Control Center, on-screen keyboard, browser app): layout grid, gesture contract, host preview, aarch64 build and flashing over recovery.
---

# NovaLinux UI skill

Reusable workflow for changing the user interface of NovaLinux, the Linux
phone OS for the Redmi Note 7 Pro (violet, 1080x2340) in this repo.

> **No-Alpine rule (2026-12-20):** the native branch
> (`feature/rust-native-userspace`) runs the same VQGraphies UI on an
> Alpine-free userspace. Any new work must follow
> `.agents/prompts/nova-native-no-alpine.md`: never add Alpine packages,
> minirootfs, `apk`, BusyBox or Alpine musl to the native tree. The legacy
> Alpine build steps below are kept only for rollback.

Read `docs/ui.md` for the full specification and `docs/ui-prompt.md` for the
short constraint list before editing.

## Repo map

| Path | Content |
|---|---|
| `tools/launcher/launcher.c` | launcher: Home (2 spaces), Control Center, keyboard (Telex VI), Settings, Files, Store, Recents, action sheets |
| `tools/ui-kit/nova-ui.{c,h}` | DRM/KMS framebuffer, evdev input, gesture classifier, drag/drop, capture regions, Vietnamese glyph marks |
| `tools/launcher/preview.c` + `preview.sh` + `ascii.py` | host preview: renders every screen to PPM/PNG without a device |
| `tools/browser/` | `nova-browser` app: Qeafbrowser engine port (`wml.c`) + nova-ui front-end |
| `tools/mtp/` | MTP responder for USB file transfer (FunctionFS) |
| `tools/ssh-exec.py` | run/put/get over SSH to the phone (needs `D:\Program\Python\python.exe`) |
| `docs/ui.md` | UI specification (screens, geometry, gestures, sleep, build) |

## Layout contract

- `1 dp = min(W,H)/360` px; every size goes through `dp(n)` (stays 3 px when
  the screen is rotated to landscape).
- 4-column content grid, `margin = gutter = 16 dp`; apps space is a 5-column
  icon grid (6 columns and other per-screen branches under `land()` when
  W > H). Interactive controls stay out of the gesture strips
  (`nv_gesture_strip_height()`, `nv_back_strip_width()`,
  `nv_status_strip_height()`).
- Each screen declares its geometry in one `*_geo()` function shared by
  drawing and hit-testing.
- Rotation is manual (no accelerometer): the Control Center Rotate toggle
  calls `nv_set_rotation((nv_rotation() + 90) % 360)` and persists the angle
  in `/opt/state/rotation`; call `layout_init()` afterwards. Apps draw on the
  logical canvas `fb.w/h`; nova-ui rotates into two physical buffers via
  `rot_copy()` + PAGE_FLIP and remaps touches in `nv_poll()`. Screens
  reachable in landscape must branch on `land()`; QEAF keeps its 720x1560
  canvas letterboxed.
- OS status bar is shown by default on every app.

## OS services contract (keyboard / clipboard / font size)

- **One keyboard, never a private one.** All text entry uses the shared
  `tools/ui-kit/nova-kb.{c,h}` layout/geometry/Telex (`kb_draw` for
  nova-ui apps, `vq_kb_draw_geo` in shell-vq). Do not add per-screen key
  tables; PIN pads are auth keypads, not text keyboards. Spec:
  `docs/keyboard.md`; engine prompt in
  `D:\desktop-webapps\VQEAFEngine\docs\KEYBOARD_PROMPT.md`.
- **One clipboard.** Copy/paste goes through
  `tools/ui-kit/nova-clipboard.{c,h}` (`nv_clip_*`): persistent
  multi-entry history in `/opt/state/clipboard.d` (TEXT/FILE/IMAGE/URI,
  max 24, dedup-to-front, legacy `/opt/state/clipboard` mirrored). Apps
  must not keep a private in-RAM clipboard as the source of truth.
  Long-press menus (Files rows/editor/reader/image, browser context
  sheets) are the copy/paste entry points; Rust browser uses the
  `vui_clip_*` FFI. Spec: `docs/clipboard.md`. Password/PIN content
  never goes to the clipboard.
- **One font size.** Settings → Accessibility cycles 85/100/115/130/150%
  in `/opt/state/font_scale`; `nv_text`/`nv_textw` and `shell_font`
  scale by it. Apps keep using their usual size parameter for geometry —
  do not hard-code a second zoom factor. QEAF apps follow
  `qeaf_font_scale_percent()` once implemented (see
  `D:\desktop-webapps\VQEAFEngine\docs\OS_SERVICES_PROMPT.md`).

## Gesture contract

| Gesture | Result |
|---|---|
| edge swipe left/right | Back |
| bottom swipe up | Home |
| bottom swipe up and hold (>=350 ms) | Recents |
| top swipe down | Control Center (pull-down shade) |
| horizontal swipe | page / space change |
| vertical swipe | scroll content (small step) |
| long press then move | drag and drop (`NV_EV_LONG` -> `NV_EV_DRAG` -> `NV_EV_DROP`) |
| touch inside `nv_capture_region()` | slider drag stream (brightness, volume) |

## Change workflow

1. Read the relevant screen code and its `*_geo()` function; never duplicate
   coordinates in the tap handler.
1. Edit `launcher.c` (or `nova-ui.c` for the input/gesture layer, or the
   browser app under `tools/browser/`).
1. Regenerate icons only if the icon set changed:
   - app icons (glossy 128 px): `python tools\make_nova_app_icons.py` in
     `D:\desktop-webapps\VPEPixel`, then `python tools\launcher\gen_color_icons.py`
     here
   - chrome/status icons (24 px masks): `python tools\make_nova_icons.py` in
     `D:\desktop-webapps\VPEPixel`, then `python tools\launcher\gen_icons.py` here
1. Verify:
   - `bash tools/launcher/preview.sh` then inspect `tools/launcher/preview-out/*.png`
     (or `python3 tools/launcher/ascii.py file.ppm` in WSL for a text view);
   - `bash tools/shell/preview.sh` for the VQE lock/home/control screens;
   - `bash tools/media/test-media.sh` for the media session daemon;
   - `bash tools/build-ui.sh` for a clean aarch64 build.
1. Update `docs/ui.md` when geometry, screens or behaviour change.

## Deploying to the phone (only when the user asks)

All commands run from the repo root; `python` means
`D:\Program\Python\python.exe` on this PC, and WSL for build steps.

1. Build the image (WSL): `bash build/make_rootfs.sh` then
   `bash build/build_boot.sh`; copy `/root/build/out/boot-novalinux.img` to
   `out/` (keep the previous file as `boot-novalinux.prev.img`) and record
   its SHA-256.
1. Enter recovery: back up the first 2 KB of `misc` (`/dev/mmcblk0p50`),
   write a 2048-byte block starting with `boot-recovery`, then
   `reboot -f` (plain `reboot` is ignored on this device).
1. Serve `out/` over HTTP on port 8000 and run
   `flash-novalinux <sha256> -y` on the phone; it writes the `boot`
   partition and verifies the read-back.
1. Restore the `misc` backup (zeros), reboot, then verify that
   `/usr/bin/nova-launcher` matches the freshly built binary's hash.

Safety: only ever write the `boot` (or `recovery`) partition with explicit
user confirmation; never touch `userdata`. If USB control is lost, ask the
user to reboot the phone (hold power ~10 s) or boot recovery with the key
combo; recovery re-creates the USB gadget from scratch.

## Utilities

- `tools/media/` - `nova-media` session daemon (socket `/run/nova-media.sock`,
  snapshot `/opt/state/media`), client API `nova-media.h`, `mediactl` CLI and
  the host test. Producers publish metadata/state/actions; system UI sends
  commands back through the daemon instead of touching the player.
- `tools/debug.py` - USB debugging: `screen`, `tap`, `swipe`, `text`, `key`,
  `space`, `launch`, `kbtext` (dump the Telex-composed input) through
  `/opt/state/debug/`.
- `tools/ui-kit/gen_font_roboto.py` - regenerate `font8x16.h` from
  `tools/ui-kit/fonts/Roboto-wd75.ttf` (SIL OFL); copy the result to
  `tools/recovery-ui/font8x16.h` too, then rerun `test-vn-render`.
- `tools/timesync.py` - set the phone clock (the RTC reads 1970, which breaks
  HTTPS certificate checks).
- `tools/serial_*.ps1` - serial console helpers (COM5).
