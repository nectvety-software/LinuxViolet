# QEAF native runtime for NovaLinux

> **QEAF OS package format (updated 2027-01-01):** `qeaf-install`,
> `qeaf-verify`, `qeaf-run`, `qeaf-preload`, `nova-app`, Nova Files and the
> launcher now install and run **`.vqg` only**. Legacy `.qeapp`, `.vqea`,
> `.vqea-run` and `.vqe` are rejected with
> `ERROR FORMAT_UNSUPPORTED ... .vqg` (see `src/qeaf-verify.c`). A `.vqg` is a
> signed ZIP containing `manifest.json` (`format="qeapp"`,
> `format_version=2`, `runtime="native"`), a `.qen` module
> (e.g. `native/arm64/app.qen`), `assets/icon.rgba`, `SIGNATURE`
> (HMAC-SHA256) and optional `PUBLISHER.SIG` (Ed25519). Details:
> [docs/qeaf.md](../../docs/qeaf.md) §1 and
> [docs/VQG_FORMAT.md](../../docs/VQG_FORMAT.md). The legacy format tables
> below describe the original upstream VQEAF SDK/runtime and are kept for
> reference.

Runs QEAPP native (`.qen`) applications built with the VQEAF SDK
(`D:\desktop-webapps\VQEAFEngine`) on the Redmi Note 7 Pro, without libc,
LVGL or Android: a freestanding ARM64 module talks to the runtime through the
matching frozen table (`qeaf_app_api_v6` for v2-v6, v7 timer + app storage,
v8 shared OS services, v9 host-brokered TCP/UDP sockets gated on
`net.internet`, v10 OS-owned system overlay gated on `ui.overlay`, v11 PCM
audio slots gated on audio.playback/audio.capture, v12 GPU slots gated on
`gpu.use`, v13 host-brokered HTTP/HTTPS + gRPC gated on `net.internet`, v14
host-brokered Bluetooth scan/RFCOMM gated on `bt.use`).

## What the two formats mean here

| Format | Content | On NovaLinux |
|---|---|---|
| `.qeapp` | ZIP: `manifest.json`, `native/<arch>/app.qen`, `assets/`, `SIGNATURE` | Installed by `qeaf-install` into `/opt/apps/<id>`; launched by the launcher |
| `.vqea` | Distribution ZIP: `manifest.vqea.json`, `payload/<x>.qeapp`, optional `fonts/`, `advanced/` | `qeaf-install` unwraps the payload `.qeapp`, copies `fonts/` and `advanced/` next to it |
| `.vqea-run` | The `qeaf-run` ELF + tar.gz payload + footer (`QEAFBNDL`) | Single executable file, AppImage style: `./Hello.vqea-run` extracts to /tmp and runs |

## Pieces

- `src/qeaf-run.c` — CLI, package/bundle extraction, lifecycle, evdev input, v7-v14 on_tick loop, handoff `home`/`recents`/`control`; selects the frozen table by module `abi_version` (v2-v6 → v6, v7, v8, …, v14).
- `src/qeaf_host.c` — 720x1560 RGB565 canvas, 8x8 glyph rasteriser, v6-v10 tables, app-private storage, clipboard/IME, host-brokered TCP/UDP sockets (ABI v9, `net.internet`), system overlay (ABI v10, `ui.overlay`), 1.5x present to 1080x2340 XRGB8888; includes `src/qeaf_services.inc` for the v11-v14 tables.
- `src/qeaf_services.inc` — v11-v14 tables. v11 audio and v12 GPU slots are permission-gated and report `QEAF_AUDIO_ERR_GENERIC` / `QEAF_GPU_ERR_GENERIC` (no audio daemon or Turnip/KGSL job path is wired into `qeaf-run` yet). v13 and v14 are real clients:
  - `src/qeaf_httpgrpc.inc` — HTTP/1.1 over POSIX sockets + OpenSSL (TLS, redirects, chunked bodies, header lookup, 1 MiB cap) and gRPC unary over TLS + HTTP/2 (ALPN `h2`, SETTINGS/PING/WINDOW_UPDATE flow control, HPACK decode with dynamic table and Huffman via `src/hpack_huffman.h`, grpc-status/grpc-message trailers, non-200 mapping). Each call runs on a worker thread so module poll calls stay non-blocking.
  - `src/qeaf_bt.inc` — Bluetooth scan on a raw HCI socket (Classic inquiry + LE active scan, 6 s window, no BlueZ/D-Bus) with a queued non-blocking poll, and RFCOMM connections over `AF_BLUETOOTH` sockets with a non-blocking connect state machine. Adapter absence reports `Bluetooth adapter unavailable` / `QEAF_BT_ERR_UNAVAILABLE`.
- `src/qen_loader.c` — validates the frozen 64-byte `.qen` header (magic, ABI 2–14, arch, FNV-1a, imports/exports), maps `code|rodata|data|bss`, `mprotect`s code pages. No module-size ceiling (the QEN1 `module_size` field is `uint32`; overflow-checked, no 8 MiB cap). `qeaf_host.c` `read_file` also has no 32 MiB cap.
- `src/qeaf-verify.c` + `src/qeaf_crypto.c` — static C verifier run by
  `qeaf-install` before extraction: safe ZIP (no traversal/symlink/duplicate/encrypted/ZIP64),
  mandatory HMAC-SHA256 `SIGNATURE`, optional Ed25519 `PUBLISHER.SIG`, manifest/id/version/entry/icon/arch/ABI/permissions, `.qen` module header/exports, and `.vqea` outer signature + payload SHA-256. Prints `VERIFY ...`/`PERM ...`/`OK` or `ERROR <CODE> <message>`.
- `rootfs-overlay/usr/bin/qeaf-install` — Android-style installer for `.qeapp`/`.vqea` of any size: verifies via `qeaf-verify`, applies update policy (same publisher fingerprint, no version downgrade unless `--allow-downgrade`), stages on `/opt/state` ext4 instead of `/tmp` tmpfs, writes hidden `.qeaf-install` metadata, swaps into `/opt/apps/<id>` by rename and preserves `<app>/data`. Supports `--verify-only`.
- `rootfs-overlay/usr/bin/qeaf-preload` + `rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp` — default (system) apps shipped in the image. `init` runs it on every boot after `/opt` is mounted and before `nova-shell`: installs/updates preloaded packages with `QEAF_INSTALLER=preload` (`.qeaf-install` gets `system=1`), keeps an installed version that is newer than the image, and writes the system-app marker `/opt/state/preload/<id>` that the shell uses to hide uninstall. VQEAF Store (`org.vqeaf.store`, ABI v9) is the first preloaded app.
- `include/` — byte-for-byte mirror of the VQEAF SDK framework headers: `framework/application_api/*.h`, `framework/render/*.h` and `libs/qeafjson/include/qeaf_json.h` (52 headers: ABI v2–v14 tables plus header-only libraries such as permissions, volume, fonts, render, web/rest/grpc/audio/bluetooth, http/http2, plyr, audiofy, cellular, visual-feedback, haptic, json, game2d/game3d and material). See `docs/qeaf-libraries.md`. Run `bash check-headers.sh` after syncing.
- `src/font8x8.h` — generated by `gen_font.py` from `Homo-OS/gui/gfx/font_5x7.c`.
- `make-qen.py` — compiles `src/*.c` with `aarch64-linux-gnu-gcc-12` (SDK flags; the SDK header mirror is passed with `-isystem`) and links with the SDK's `qenlink.py`/`qen.py`.
- `check-headers.sh` — verifies the 34-header mirror against VQEAFEngine byte-for-byte and syntax-compiles each header freestanding for x86_64 and arm64 (`HEADERS_OK`).
- `../drives-rs` — Rust user-space bridge for the violet driver/firmware stack; implements the SDK `qeaf_drives_api()` census plus `nova-drives` CLI and `libnova_drives.a` (see `docs/drives.md`).
- `qeaf-bundle.py` — builds the self-extracting single file.
- `make_test_packages.py` — builds the arm64 hello package set under `test/`.
- `build-verify.sh` — builds `qeaf-verify` (static aarch64).
- `test-host.sh` — x86_64 build of the same runtime + template module + ABI v7 timer/storage, v8 OS services and v9 internet connectivity probes, headless snapshot to PNG. (`qeaf-verify.c` can be built for host tests with
  `gcc -O2 -I src -o qeaf-verify-host src/qeaf-verify.c src/qeaf_crypto.c`.)

## Usage on the device

Current QEAF OS (`.vqg` only):

```sh
qeaf-verify /tmp/MyApp.vqg         # verify HMAC/Ed25519 signature, manifest and .qen
qeaf-install /tmp/MyApp.vqg        # install into /opt/apps/<id> (launcher entry)
qeaf-run /opt/apps/<id>            # extracted app directory
```

Historical upstream SDK/runtime formats (no longer accepted by QEAF OS):

```sh
qeaf-run /tmp/Hello.qeapp          # unzip + run
qeaf-run /tmp/Hello.vqea           # unwrap payload .qeapp + run
./Hello.vqea-run                   # self-extracting bundle
qeaf-install /tmp/Hello.vqea       # legacy install
```

Environment: `QEAF_SNAPSHOT=/tmp/frame.ppm` dumps the first canvas frame;
`QEAF_HEADLESS=1` skips DRM/fbdev (works over SSH while the launcher owns the
display master). A manifest may set `"orientation": "landscape"`; `qeaf-run`
then uses a 1560x720 logical canvas and rotates the display. `QEAF_TEST_TOUCHES`
is a test-only input injector used by the sample tests.

Before a `.vqea` runs, `qeaf-run` checks `manifest.vqea.json`: `format` must be
`vqea`, `format_version` must be 1, the payload path must equal `entry`, and the
payload size and SHA-256 must match the `package` object. The parser reads
`package.size` / `package.sha256` directly, so `asset_library.size` and
`fonts[].size` cannot be mistaken for the payload values. A missing or malformed
`SIGNATURE` entry also stops the run. The device reports the reason, for example
`qeaf-run: .vqea rejected: payload sha256 does not match manifest`. The HMAC
key stays in the SDK, so the signature value itself is checked by
`vqea.py validate`.

System gestures (NovaGesture, rotation-aware): a horizontal swipe in from the
left or right edge sends `KEY_BACK` and keeps the app running; a fast swipe up
from the bottom edge suspends the process (`SIGSTOP`) and hands off `home`,
while resting 350 ms past the bottom threshold hands off `recents` (process
and game state are preserved and resumed by the shell); a top-edge swipe saves
the frame and hands off `control` for the Control Center overlay. Short touches
inside the edge zones are replayed to the app.

## Store flow

The launcher downloads `<store>/index.txt` (`id|name|file|sha|size`), fetches
the package, checks SHA-256 and either untars `.tgz` store apps or hands the
file to `qeaf-install`. The installer writes `app.conf` (`NAME`, `EXEC=run.sh`,
`ICON`) and a `run.sh` that execs `qeaf-run` with the app directory.

## Build

```sh
bash build.sh                     # -> ./qeaf-run (static aarch64)
bash test-host.sh                 # x86_64 runtime + template -> test/host.png
python3 make_test_packages.py     # hello.qeapp / hello.vqea / hello.vqea-run
```

`build.sh` links the v13 HTTP/HTTPS + gRPC service against a **static aarch64
OpenSSL**. The default directory is `/root/build/qeaf-aarch64-openssl` (override
with `QEAF_OPENSSL_DIR`); it must contain:

```
include/openssl/ssl.h ...            # headers (plus aarch64 configuration.h,
                                     # opensslconf.h from the arm64 package)
lib/libssl.a  lib/libcrypto.a
lib/libz.a  lib/libzstd.a  lib/libjitterentropy.a
```

Those archives came from Ubuntu arm64 debs (`libssl-dev`, `zlib1g-dev`,
`libzstd-dev`, `libjitterentropy3-dev` from `ports.ubuntu.com/pool/...`, e.g.
`libssl-dev_3.5.5-1ubuntu3_arm64.deb`), unpacked with `dpkg-deb -x`. The x86_64
host test build uses the host's `libssl-dev` (`-lssl -lcrypto -pthread`).

`build/make_rootfs.sh` builds `qeaf-run` into the initramfs and installs
`/usr/bin/qeaf-install`.
