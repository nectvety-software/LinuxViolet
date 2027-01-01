# NovaLinux (violet)

**[Tiếng Việt](README.md) | English**

A pure Linux system for the **Xiaomi Redmi Note 7 Pro** (`violet`, Snapdragon 675 /
SM6150), with no Android userspace and no LVGL. The UI draws directly through
DRM/KMS; native apps run on the QEAF runtime (ABI v2–v9; current v9 adds
`net.internet` TCP/UDP sockets). Changelog: [CHANGELOG.md](CHANGELOG.md).
Release downloads (boot and recovery images):
[Releases](https://github.com/nectvety-software/LinuxViolet/releases).

## Components

- **Launcher** (`tools/launcher`): 2-space Home (dashboard/apps), Control Center,
  on-screen keyboard (Vietnamese Telex), Settings, Files, Music + Player,
  Recents, drag-and-drop dock, shared multi-entry system clipboard.
- **VQE shell** (`tools/shell`): main interface running on VQE (Home, Apps,
  Control Center, Recents, Vietnamese Settings); controls Wi-Fi/BT, flashlight,
  rotation, volume, CPU mode, vibration, deep sleep and power; shares one OS
  keyboard with a Clipboard button and a history picker for Wi-Fi / folder rename.
- **nova-hw** (`tools/hw`): native hardware control/diagnostics CLI
  (`status`, `torch`, `vibrate`, `battery`, `thermal`, `cpu`, `gpu`,
  `storage`, `usb`, `sleep`, `display`).
- **UI kit** (`tools/ui-kit`): DRM/KMS framebuffer, evdev, gesture recognition,
  drag-and-drop, region capture for sliders.
- **QEAF runtime** (`tools/qeaf`): installs and runs signed **`.vqg`** packages
  (ZIP with `manifest.json`, `.qen` module, `assets/icon.rgba`, HMAC-SHA256
  `SIGNATURE`, optional Ed25519 `PUBLISHER.SIG`); legacy `.qeapp` / `.vqea` /
  `.vqea-run` are rejected with `ERROR FORMAT_UNSUPPORTED`. See
  [docs/qeaf.md](docs/qeaf.md), [docs/VQG_FORMAT.md](docs/VQG_FORMAT.md).
- **Driver/firmware** (`tools/drives-rs`): 19 vendor `no_std` Rust crates from
  `REDMI-NOTE-7-PRO/drives` plus the `drv-os` bridge; `nova-drives` CLI
  (HAL with 27 features, ELF/MDT/BDF firmware parser, NMEA/SMS/IR/QMI codecs,
  battery/charger/rotation/cpufreq/storage models), C ABI `libnova_drives.a`
  and `qeaf_drives_api()` for language runtimes/distributed services;
  docs in `docs/drives.md`.
- **Firefox browser** (`/opt/apps/org.mozilla.firefox`, package
  `org.mozilla.firefox`): Firefox ESR/Gecko (L1 fork) through an Xorg modesetting
  display bridge and uinput/XTest; see `docs/gecko-phase0-report.md`. On Nova
  Native Userspace (without Alpine) the launcher is the static Rust ELF
  `nova-firefox` (`tools/firefox-harness-rs`: mount/chroot(2)/Xorg/UI inside
  `/opt/geckoroot`, `app.conf` `EXEC=/opt/state/novabrowser-gecko/nova-firefox`).
  Supports text selection with native Copy/Cut/Paste/Select All toolbar, pasting
  into empty inputs, link downloads and long-press «Lưu ảnh» (Save image) into
  `/opt/state/Downloads`, plus a Downloads screen and completion/progress cards.
- **Fallback C browser** (`tools/browser`): WML/HTML engine ported from
  Qeafbrowser v1.7 + QuickJS (no Chromium), pages fetched with `wget`;
  binary `nova-browser-c`.
- **Media** (`tools/media`, `tools/media-rs`, `tools/music`, `tools/gallery`):
  native OS library playing MP3/WAV and video via dlopen'd FFmpeg 9 in
  `/opt/ffmpeg/lib`, Rust player `nova-music-player`, `nova-music` app
  (library + now playing), `nova-gallery` (Google Photos style),
  `nova-media` session daemon.
- **MTP responder** (`tools/mtp`): file transfer over USB (FunctionFS).
- **Bluetooth** (`tools/bt`): `btattach`, raw HCI HAL, WCN3990 diagnostics.
- **Recovery** (`rootfs-overlay-recovery`): flashes boot/recovery with SHA-256
  verification and read-back.

## Hardware status (measured on device 2027-01-01 08:40 UTC+7)

Per-item details and evidence:
[docs/COMPATIBILITY_MATRIX.md](docs/COMPATIBILITY_MATRIX.md),
[docs/HARDWARE_COMPATIBILITY.md](docs/HARDWARE_COMPATIBILITY.md) (section
"Đo lại trên máy 2027-01-01") and
[docs/GPU_CPU_AUDIT_2026-12-31.md](docs/GPU_CPU_AUDIT_2026-12-31.md).
Kernel `4.14.357-openela-perf-ge03e5ba22586-dirty #10` (built 12/31 13:43 UTC);
measured over SSH via RNDIS `192.168.42.1` and Wi-Fi `192.168.0.7`, `uptime`
2 minutes at measurement time (the device had just rebooted during testing).

| Feature group | Measured status |
|---|---|
| Display, touchscreen, power/volume keys | **OK** — DSI-1 `nt36672a` 1080×2340, backlight `4095/4095`; `NVTCapacitiveTouchScreen` (`event1`), `qpnp_pon` (`event0`), `gpio-keys` (`event2`) |
| CPU frequency / cpufreq | **PARTIAL** — 8 CPUs, governor `schedutil`; `policy0` (CPU0–5) `1708800 kHz`, `policy6` (CPU6–7) `2016000 kHz`; `min` is pinned back to `max` after reboot (the 12/31 fix is not persistent across reboot) |
| Wi-Fi | **OK** — `wlan0` WPA2-PSK `TOTOLINK_A720R` 2.4 GHz (CCMP), DHCP `192.168.0.7`, 0% packet loss pinging gateway `192.168.0.1` |
| Bluetooth | **OK (controller)** — `hci0` on `ttyHS0` (WCN3990), `02:A9:B9:2A:EF:DC`, name `LinuxViolet-Phone`, Powered/Discoverable/Pairable, Audio Source UUID; A2DP with a real headset not yet verified |
| GPU KGSL / Vulkan (Adreno 612) | **OK** — `/dev/kgsl-3d0` `Adreno612v1`, `/dev/dri/card0` + `renderD128`; `gpu-vk-probe` Turnip `pixel_check=PASS`, 200 submits avg `0.297 ms` (~3365 fps), devfreq `290–845 MHz`, governor `msm-adreno-tz` |
| OpenGL ES / EGL (Mesa freedreno) | **BLOCKED** — vendor kernel 4.14 has KGSL only, no `drm/msm` GPU; UI still renders on CPU (`gles_frame_test` fallback) |
| Flashlight, camera flash, vibration | **OK** — `led:torch_0|1` (`100/900`), `led:flash_0|1` (`900/1500`), `led:switch_0|1`, `vibrator`; `nova-hw torch/vibrate`, Control Center, lock screen |
| Audio | **PARTIAL** — card 0 `sm6150idpsndcar`, `aplay -l` playback, `/dev/snd/*`, ADSP `ONLINE`, jack `event3/4/5` (`Headset/Button/USB_3_5 Jack`); TAS2563 speaker routing, ACDB calibration and UI still missing |
| Storage / userdata `/opt` | **OK** — eMMC `mmcblk0p87` ext4 rw `11166 MB/109024 MB` (10%); `/` is a RAM initramfs |
| Charging / battery level | **OK** — `100% Full`, `4381 mV`, `27.0 °C`, `health=Good`; charger `online USB_CDP` `4.78 V`; `nv_batt_capacity()` applies OCV correction |
| Temperature | **OK** — multiple `thermal_zone*` readable; `nova-hw status` `max_temp=75.0 °C` (CPU 42–43 °C at measurement) |
| USB gadget | **OK** — `udc.state=configured`, RNDIS + `/dev/ttyGS0`; MTP FunctionFS code present, file transfer not measured in this run |
| Camera | **PARTIAL** — `/dev/video0..2,32,33`, `/dev/media0..1`, 27 `v4l-subdev*`; dmesg rear `imx586` (`0x586`, slave `0x34`) `Probe/ACQUIRE/START_DEV Success`; no musl capture app/CamX HAL yet, front sensor (`0xd8`) not identified |
| Fingerprint | **PARTIAL** — QSEECOM loads `fpctzapp` TA (`fpsensor=fpc`), `nova-fptouch` vibrates on sensor touch; no capture/matching and no `/dev/fingerprint` yet |
| Modem / calls, SMS, data | **PARTIAL** — `subsys.modem=ONLINE`, `qmi.smdcntl8=present`; no QMI telephony daemon yet |
| Sensors, auto-rotation | **BLOCKED** — IIO has only 2 PMIC VADC devices (`pm6150`, `pm6150l`), ADSP `sensor_pd` ONLINE but no accel/gyro/prox/light |
| Deep sleep | **MISSING** — `kernel_low_power=off`, `power_states=freeze mem`, `ui_deep_sleep=0`, `suspend.success=0` |
| FM radio | **MISSING** — no `/dev/radio*` (V4L2 radio disabled in kernel) |
| GPS | **MISSING** — no `/dev/gnss*` / GNSS daemon |

Note: the device rebooted during measurement; the 12/31 `cpufreq` fix does not
keep `min < max` across reboot (see `docs/GPU_CPU_AUDIT_2026-12-31.md`) and needs
to be applied from init/boot to persist.

## Build and flash

Requirements: WSL (`aarch64-linux-gnu-gcc-12`), Python 3 on the PC, phone
connected over USB (SSH `root@192.168.42.1`).

```sh
bash tools/build-ui.sh          # build UI apps for aarch64
bash build/make_rootfs.sh       # build initramfs
bash build/build_boot.sh        # package boot image
```

Flashing: `tools\auto.ps1 -Flash` (build → recovery → flash → verify) or follow
[docs/novalinux.md](docs/novalinux.md). Ready-made `boot-novalinux.img` and
`recovery-novalinux.img` with SHA-256 checksums are published in
[Releases](https://github.com/nectvety-software/LinuxViolet/releases).

## Documentation

See [docs/README.md](docs/README.md): system, UI, QEAF, Wi-Fi, Bluetooth,
telephony, audio and HTTP server.
