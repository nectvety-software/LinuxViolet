#!/usr/bin/env python3
"""NovaLinux OS UI component libraries in VQE format 1 (.vqe).

Canonical sources live in tools/ui-kit/ (statusbar, keyboard, clipboard,
gesture, UI core, scrolling, flashlight).  The script packs each component as its own `.vqe`
package (manifest.vqe.json + checksums.sha256 + include/ + src/ + lib/ +
docs/) plus the `org.novalinux.osui` bundle, resolves a bundle into a
consumer include/lib tree, and verifies checksums.  The format matches
VQEAFEngine's `sdk/tools/vqe.py` so the same packages can be consumed and
inspected by the developer SDK.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parents[2]
UI = ROOT / "tools" / "ui-kit"
VQG = ROOT / "tools" / "vqg" / "engine"
DOCS = ROOT / "docs"
DEFAULT_OUT = ROOT / "out" / "vqe"

FORMAT_NAME = "vqe"
FORMAT_VERSION = 1
VERSION = "0.1.0"
CC = os.environ.get("VQE_OS_CC", "aarch64-linux-gnu-gcc-12")
AR = os.environ.get("VQE_OS_AR", "aarch64-linux-gnu-ar")
TARGET = "aarch64-linux-gnu"


def source_specs():
    def pkg(key, name, description, headers, sources, copy, docs, lib,
            components, deps=()):
        return {
            "key": key,
            "id": "org.novalinux." + key,
            "file": "novalinux-%s-%s.vqe" % (key, VERSION),
            "name": name,
            "description": description,
            "headers": ["include/" + h for h in headers],
            "sources": sources,
            "copy": copy,
            "docs": docs,
            "lib": lib,
            "components": components,
            "deps": list(deps),
        }

    return [
        pkg(
            "home-indicator",
            "NovaLinux Home Indicator and safe area",
            "Shared OS bottom Home Indicator: auto-contrast pill overlay, "
            "bottom safe-area inset helpers, and input arbitration in the "
            "gesture inset (quick swipe Home, hold Recents, horizontal bar "
            "swipe prev/next recent app).",
            ["nova-home-indicator.h"],
            [(UI / "nova-home-indicator.c", ["-I", str(UI)])],
            [
                ("include/nova-home-indicator.h", UI / "nova-home-indicator.h"),
                ("src/nova-home-indicator.c", UI / "nova-home-indicator.c"),
            ],
            ["docs/home-indicator.md"],
            "lib/libnova-home-indicator.a",
            [
                ("safe-area", "nv_hi_default_safe_bottom",
                 "include/nova-home-indicator.h",
                 "Bottom safe-area inset and content-height helpers"),
                ("gesture", "nv_hi_touch_down",
                 "include/nova-home-indicator.h",
                 "Bottom inset touch slop, axis lock and gesture arbitration"),
                ("overlay", "nv_hi_draw_fb",
                 "include/nova-home-indicator.h",
                 "Auto-contrast rounded Home Indicator overlay drawing"),
                ("metrics", "nv_hi_metrics",
                 "include/nova-home-indicator.h",
                 "dp-scaled bar, safe-area and gesture-inset geometry"),
            ],
        ),
        pkg(
            "clipboard",
            "NovaLinux system clipboard",
            "Persistent OS-wide clipboard history (text, files/folders, "
            "images, URIs) shared by Files, browsers, launcher, shell, QEAF "
            "runtime and installed apps.",
            ["nova-clipboard.h"],
            [(UI / "nova-clipboard.c", ["-I", str(UI)])],
            [
                ("include/nova-clipboard.h", UI / "nova-clipboard.h"),
                ("src/nova-clipboard.c", UI / "nova-clipboard.c"),
            ],
            ["docs/clipboard.md"],
            "lib/libnova-clipboard.a",
            [
                ("history", "nv_clip_count", "include/nova-clipboard.h",
                 "Clipboard history count/kind/label queries"),
                ("add", "nv_clip_add_text", "include/nova-clipboard.h",
                 "Add text, URI, file or mixed file lists"),
                ("read", "nv_clip_text", "include/nova-clipboard.h",
                 "Read TEXT/URI payloads and path lists"),
                ("latest", "nv_clip_latest_text", "include/nova-clipboard.h",
                 "Newest text/file lookup for paste"),
            ],
        ),
        pkg(
            "copy-paste",
            "NovaLinux copy/paste selection library",
            "Shared long-press text selection, sanitised paste and floating "
            "Copy/Cut/Paste/Select-All toolbar for native apps, backed by the "
            "OS clipboard and Nova UI font/geometry.",
            ["nova-copypaste.h"],
            [(UI / "nova-copypaste.c", ["-I", str(UI)]),
             (UI / "nova-copypaste-ui.c", ["-I", str(UI), "-I", str(VQG)]),
             ],
            [
                ("include/nova-copypaste.h", UI / "nova-copypaste.h"),
                ("src/nova-copypaste.c", UI / "nova-copypaste.c"),
                ("src/nova-copypaste-ui.c", UI / "nova-copypaste-ui.c"),
            ],
            ["docs/copy-paste.md"],
            "lib/libnova-copypaste.a",
            [
                ("selection", "nv_cp_select_word", "include/nova-copypaste.h",
                 "UTF-8 word/line selection, extend and range helpers"),
                ("clipboard", "nv_cp_copy", "include/nova-copypaste.h",
                 "Copy/cut/paste/apply over the shared OS clipboard"),
                ("toolbar", "nv_cp_toolbar_plan", "include/nova-copypaste.h",
                 "Floating toolbar layout, hit testing and drawing"),
                ("hit", "nv_cp_hit_offset", "include/nova-copypaste.h",
                 "Text-column hit testing and width measurement"),
            ],
            deps=("org.novalinux.clipboard", "org.novalinux.ui"),
        ),
        pkg(
            "gesture",
            "NovaLinux navigation gestures",
            "NovaGesture Core: rotation-aware Home/Recents/Back/Control "
            "Center gesture recognition and arbitration.",
            ["nova-gesture.h"],
            [(UI / "nova-gesture.c", ["-I", str(UI)])],
            [
                ("include/nova-gesture.h", UI / "nova-gesture.h"),
                ("src/nova-gesture.c", UI / "nova-gesture.c"),
            ],
            ["docs/gesture.md"],
            "lib/libnova-gesture.a",
            [
                ("config", "ng_config_defaults", "include/nova-gesture.h",
                 "Gesture configuration load/save"),
                ("geometry", "ng_set_screen", "include/nova-gesture.h",
                 "Rotation-aware activation zones and thresholds"),
                ("touch", "ng_begin", "include/nova-gesture.h",
                 "Touch sample state machine and commit"),
                ("state", "ng_state", "include/nova-gesture.h",
                 "Live state/zone/progress queries"),
            ],
            deps=("org.novalinux.home-indicator",),
        ),
        pkg(
            "volume",
            "NovaLinux central audio volume state",
            "Shared 4-stream central Audio/Volume State (Media, Ring/"
            "Notification, Alarm, Call) with persisted levels, sequence "
            "events, playback routing markers, mute/DND and mixer apply "
            "through /usr/bin/volume-set.",
            ["nova-volume.h"],
            [(UI / "nova-volume.c", ["-I", str(UI)])],
            [
                ("include/nova-volume.h", UI / "nova-volume.h"),
                ("src/nova-volume.c", UI / "nova-volume.c"),
            ],
            ["docs/audio-volume.md"],
            "lib/libnova-volume.a",
            [
                ("state", "nv_vol_state_load", "include/nova-volume.h",
                 "Central state persistence, legacy migration and event seq"),
                ("levels", "nv_vol_set_level", "include/nova-volume.h",
                 "Per-stream clamp, mute/DND, selected stream and apply"),
                ("routing", "nv_vol_route_stream", "include/nova-volume.h",
                 "Call/alarm/ring/media active routing and markers"),
                ("mixer", "nv_vol_apply", "include/nova-volume.h",
                 "Push one stream to the system mixer helper"),
            ],
        ),
        pkg(
            "alert",
            "NovaLinux ringtone and alarm control",
            "Independent ringtone/notification and alarm control: built-in "
            "tone WAV or .wav/.mp3 playback through dedicated ALSA PCMs "
            "(ring/alarm with RingMaster/AlarmMaster), loop/stop/DND rules, "
            "central ring/alarm volume control and active stream markers.",
            ["nova-alert.h"],
            [(UI / "nova-alert.c", ["-I", str(UI)])],
            [
                ("include/nova-alert.h", UI / "nova-alert.h"),
                ("src/nova-alert.c", UI / "nova-alert.c"),
            ],
            ["docs/audio-alert.md"],
            "lib/libnova-alert.a",
            [
                ("play", "nv_alert_play", "include/nova-alert.h",
                 "Play saved/tone/file in the ring or alarm channel"),
                ("tone", "nv_alert_play_tone", "include/nova-alert.h",
                 "Built-in chime/notify/alarm/urgent tone playback"),
                ("stop", "nv_alert_stop", "include/nova-alert.h",
                 "Stop/reap loop and release active marker"),
                ("volume", "nv_alert_set_volume", "include/nova-alert.h",
                 "Independent ring/alarm volume via central state"),
                ("sound", "nv_alert_set_sound", "include/nova-alert.h",
                 "Persist default ring/alarm sound selection"),
            ],
            deps=("org.novalinux.volume",),
        ),
        pkg(
            "media-volume",
            "NovaLinux media playback volume",
            "Dedicated Media (music/video) volume library: central Media level "
            "control, Media playback activity marker, and live click-free "
            "software gain for interleaved S16 PCM played through the "
            "`mediaplay` ALSA PCM (bypassing SoftMaster).",
            ["nova-media-volume.h"],
            [(UI / "nova-media-volume.c", ["-I", str(UI)])],
            [
                ("include/nova-media-volume.h", UI / "nova-media-volume.h"),
                ("src/nova-media-volume.c", UI / "nova-media-volume.c"),
            ],
            ["docs/media-volume.md"],
            "lib/libnova-media-volume.a",
            [
                ("level", "nv_mvol_level", "include/nova-media-volume.h",
                 "Read the central Media level"),
                ("control", "nv_mvol_set_level", "include/nova-media-volume.h",
                 "Set/adjust Media volume and apply mixer"),
                ("active", "nv_mvol_set_active", "include/nova-media-volume.h",
                 "Media playback marker for hardware keys/HUD routing"),
                ("gain", "nv_mvol_process_s16", "include/nova-media-volume.h",
                 "Live ramped software gain for S16 PCM"),
            ],
            deps=("org.novalinux.volume",),
        ),
        pkg(
            "ui",
            "NovaLinux UI core",
            "Direct DRM/KMS framebuffer + evdev UI kit: themes, fills, "
            "rounded shapes, Roboto/Material Icons text, volume HUD, rotation.",
            ["nova-ui.h"],
            [(UI / "nova-ui.c", ["-I", str(UI), "-I", str(VQG)])],
            [
                ("include/nova-ui.h", UI / "nova-ui.h"),
                ("src/nova-ui.c", UI / "nova-ui.c"),
                ("src/font8x16.h", UI / "font8x16.h"),
                ("src/nova-xlit.h", UI / "nova-xlit.h"),
                ("src/vendor/stb_truetype.h",
                 ROOT / "tools" / "vqg" / "engine" / "vendor" / "stb_truetype.h"),
            ],
            ["docs/ui.md"],
            "lib/libnova-ui.a",
            [
                ("init", "nv_ui_init", "include/nova-ui.h",
                 "Init/release DRM, fb, evdev and backlight"),
                ("present", "nv_present", "include/nova-ui.h",
                 "Present the framebuffer (page flip/rotation)"),
                ("input", "nv_poll", "include/nova-ui.h",
                 "Poll touch/key/gesture events"),
                ("draw", "nv_fill", "include/nova-ui.h",
                 "Fill, rounded rect, text and Material Icons drawing"),
                ("theme", "nv_theme", "include/nova-ui.h",
                 "Dark/light theme and semantic colours"),
                ("volume", "nv_volume_draw", "include/nova-ui.h",
                 "System volume HUD overlay"),
            ],
            deps=("org.novalinux.gesture", "org.novalinux.volume",
                  "org.novalinux.home-indicator"),
        ),
        pkg(
            "statusbar",
            "NovaLinux status bar",
            "Shared OS status bar: clock, Wi-Fi, signal, battery percent "
            "(IR-compensated OCV) and Material Icons battery glyph/colours "
            "used by the shell, system apps, Browser, QEAF runtime and "
            "external apps.",
            ["nova-status.h"],
            [(UI / "nova-status.c",
              ["-I", str(UI), "-I", str(VQG)])],
            [
                ("include/nova-status.h", UI / "nova-status.h"),
                ("src/nova-status.c", UI / "nova-status.c"),
            ],
            ["docs/STATUS_BAR.md"],
            "lib/libnova-status.a",
            [
                ("collect", "nv_status_collect", "include/nova-status.h",
                 "Collect clock, Wi-Fi, signal and battery state"),
                ("battery", "nv_batt_capacity", "include/nova-status.h",
                 "Battery percent with IR-compensated OCV correction"),
                ("glyph", "nv_batt_glyph_cp", "include/nova-status.h",
                 "Shared Material Icons battery glyph selection"),
                ("colors", "nv_batt_color", "include/nova-status.h",
                 "Shared battery semantic colours"),
                ("accent", "nv_sb_accent", "include/nova-status.h",
                 "Shared connected Wi-Fi / charging accent colour"),
                ("draw", "nv_status_bar", "include/nova-status.h",
                 "Paint the 24 dp status strip"),
            ],
            deps=("org.novalinux.ui",),
        ),
        pkg(
            "keyboard",
            "NovaLinux system keyboard",
            "One OS on-screen keyboard: layouts, geometry, hit testing, "
            "Vietnamese Telex composition, clipboard history panel and "
            "voice dictation (nova-kb-voice helper API) used by shell, apps, "
            "Browser and QEAF runtime overlay.",
            ["nova-kb.h", "nova-kb-voice.h"],
            [(UI / "nova-kb.c", ["-I", str(UI)])],
            [
                ("include/nova-kb.h", UI / "nova-kb.h"),
                ("include/nova-kb-voice.h", UI / "nova-kb-voice.h"),
                ("src/nova-kb.c", UI / "nova-kb.c"),
            ],
            ["docs/keyboard.md"],
            "lib/libnova-keyboard.a",
            [
                ("layout", "kb_layout", "include/nova-kb.h",
                 "Keyboard rows and geometry"),
                ("draw", "kb_draw", "include/nova-kb.h",
                 "Draw keys, toolbar and clipboard panel"),
                ("hit", "kb_hit", "include/nova-kb.h",
                 "Key and toolbar hit testing"),
                ("telex", "kb_telex_key", "include/nova-kb.h",
                 "Vietnamese Telex state machine"),
                ("clipboard", "kb_clip_draw", "include/nova-kb.h",
                 "Clipboard history panel in the keyboard area"),
            ],
            deps=("org.novalinux.ui", "org.novalinux.clipboard"),
        ),
        pkg(
            "scrolling",
            "NovaLinux scrolling engine",
            "Shared scrolling engine: touch slop and axis lock, relative "
            "delta accumulation with clamping, immediate fling cancellation "
            "on touch-down, gesture guards and nested child-to-parent "
            "handoff, anchor-preserving reflow on content/rotation changes, "
            "recent-sample velocity with exponential fling and elastic "
            "overscroll, VSync frame pacing (60/120 Hz), work-allowed signal "
            "and viewport culling/view recycling helpers.",
            ["nova-scroll.h"],
            [(UI / "nova-scroll.c", ["-I", str(UI)])],
            [
                ("include/nova-scroll.h", UI / "nova-scroll.h"),
                ("src/nova-scroll.c", UI / "nova-scroll.c"),
            ],
            ["docs/scrolling.md"],
            "lib/libnova-scroll.a",
            [
                ("config", "nv_scroll_config_default", "include/nova-scroll.h",
                 "Touch slop, axis lock, fling and bounce defaults"),
                ("input", "nv_scroll_touch_down", "include/nova-scroll.h",
                 "Touch slop/axis lock, relative deltas, guards and nested "
                 "handoff; cancels fling immediately"),
                ("physics", "nv_scroll_tick", "include/nova-scroll.h",
                 "Exponential fling deceleration and elastic overscroll "
                 "settle with clamped frame dt"),
                ("reflow", "nv_scroll_reflow", "include/nova-scroll.h",
                 "Anchor-preserving metrics update for content/rotation "
                 "changes"),
                ("culling", "nv_scroll_visible_range_uniform",
                 "include/nova-scroll.h",
                 "Viewport culling and recycled view slot helpers"),
                ("pacing", "nv_scroll_pacer_init", "include/nova-scroll.h",
                 "60/120 Hz VSync frame pacer and work-allowed queries"),
            ],
        ),
        pkg(
            "flashlight",
            "NovaLinux flashlight / flash LED driver",
            "PM6150L qpnp-flash-led-v2 flashlight and camera flash control "
            "ported from drv-power::flashlight: 3-bit hardware levels, "
            "Torch/Flash channel mutual exclusion, LED switch enable nodes, "
            "1000/500/200 mA thermal derating at 60/80 C, fault bits and "
            "shared shell/nova-hw state.",
            ["nova-flashlight.h"],
            [(UI / "nova-flashlight.c", ["-I", str(UI)])],
            [
                ("include/nova-flashlight.h", UI / "nova-flashlight.h"),
                ("src/nova-flashlight.c", UI / "nova-flashlight.c"),
            ],
            ["docs/flashlight.md"],
            "lib/libnova-flashlight.a",
            [
                ("driver", "nv_flash_torch_set", "include/nova-flashlight.h",
                 "Torch on/off/brightness with LED switch enable"),
                ("flash", "nv_flash_flash_set", "include/nova-flashlight.h",
                 "Camera flash strobe channel mutual exclusion"),
                ("thermal", "nv_flash_poll", "include/nova-flashlight.h",
                 "PM6150L die temperature and 1000/500/200 mA derating"),
                ("faults", "nv_flash_take_faults", "include/nova-flashlight.h",
                 "Latched open/short/droop faults and safe shutdown"),
            ],
        ),
    ]


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    return sha256_bytes(Path(path).read_bytes())


def run(cmd):
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if proc.returncode != 0:
        sys.stderr.write("command failed: %s\n%s\n" % (
            " ".join(str(c) for c in cmd), proc.stdout.decode("utf-8", "replace")))
        raise SystemExit(1)
    return proc.stdout


def build_archive(spec, work):
    if not spec["sources"]:
        return b""
    objs = []
    for idx, (src, extra_args) in enumerate(spec["sources"]):
        src = Path(src)
        if not src.is_file():
            raise SystemExit("missing source: %s" % src)
        obj = work / ("%s-%d.o" % (spec["key"], idx))
        cmd = [CC, "-c", "-Os", "-ffunction-sections", "-fdata-sections",
               "-Wno-unused-parameter", "-U_FORTIFY_SOURCE",
               "-D_FORTIFY_SOURCE=0", "-I", str(UI), "-I", str(VQG)]
        cmd += extra_args
        cmd += [str(src), "-o", str(obj)]
        run(cmd)
        objs.append(str(obj))
    archive = work / Path(spec["lib"]).name
    if archive.exists():
        archive.unlink()
    run([AR, "rcs", str(archive)] + objs)
    return archive.read_bytes()


def manifest_for(spec):
    deps = []
    for dep in spec["deps"]:
        deps.append({"id": dep, "version": "=" + VERSION})
    return {
        "format": FORMAT_NAME,
        "format_version": FORMAT_VERSION,
        "id": spec["id"],
        "name": spec["name"],
        "version": VERSION,
        "kind": "component",
        "description": spec["description"],
        "architecture": ["arm64"],
        "target": TARGET,
        "dependencies": deps,
        "components": [
            {"name": n, "symbol": s, "header": h, "summary": d}
            for (n, s, h, d) in spec["components"]
        ],
        "include_dirs": ["include"],
        "headers": list(spec["headers"]),
        "libs": [{"group": spec["key"], "path": spec["lib"],
                  "type": "static", "system": []}],
        "assets": [],
        "docs": list(spec["docs"]),
        "examples": [],
    }


def make_package(spec, out_dir, work):
    entries = {}
    for dst, src in spec["copy"]:
        src = Path(src)
        if not src.is_file():
            raise SystemExit("%s: missing copy source %s" % (spec["key"], src))
        entries[dst] = src.read_bytes()
    entries[spec["lib"]] = build_archive(spec, work)
    for doc in spec["docs"]:
        src = DOCS / doc.split("/", 1)[1] if doc.startswith("docs/") else ROOT / doc
        if not src.is_file():
            raise SystemExit("%s: missing doc %s" % (spec["key"], src))
        entries[doc] = src.read_bytes()
    entries["manifest.vqe.json"] = (
        json.dumps(manifest_for(spec), indent=2, ensure_ascii=False) + "\n"
    ).encode("utf-8")
    lines = []
    for name in sorted(entries):
        lines.append("%s  %s" % (sha256_bytes(entries[name]), name))
    entries["checksums.sha256"] = ("\n".join(lines) + "\n").encode("ascii")
    path = out_dir / spec["file"]
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(entries):
            info = zipfile.ZipInfo(name, (2024, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, entries[name])
    return path, entries


def make_bundle(specs, out_dir):
    members = []
    deps = []
    entries = {}
    for spec in specs:
        path = out_dir / spec["file"]
        data = path.read_bytes()
        rel = "payload/" + spec["file"]
        entries[rel] = data
        members.append({"id": spec["id"], "version": VERSION, "path": rel})
        deps.append({"id": spec["id"], "version": "=" + VERSION})
    readme = (
        "# NovaLinux OS UI component libraries (.vqe)\n\n"
        "Bundle of twelve OS UI/audio/scrolling/home-indicator/flashlight "
        "components built from LinuxViolet `tools/ui-kit/`: "
        "`org.novalinux.home-indicator`, `org.novalinux.clipboard`, "
        "`org.novalinux.copy-paste` (shared text selection + Copy/Paste "
        "toolbar), "
        "`org.novalinux.gesture`, `org.novalinux.volume` (central four-stream "
        "audio state), `org.novalinux.alert` (independent ringtone/alarm "
        "control), `org.novalinux.media-volume` (live music/video PCM gain), "
        "`org.novalinux.ui`, `org.novalinux.statusbar`, "
        "`org.novalinux.keyboard`, `org.novalinux.scrolling`, "
        "`org.novalinux.flashlight`.  Every system "
        "app, the VQE shell, the "
        "Rust browser/music/video front-ends and the QEAF runtime (including "
        "externally installed `.qeapp` apps) link the same packages so a "
        "single rebuild/flash updates the whole UI consistently.\n"
    ).encode("utf-8")
    entries["README.md"] = readme
    manifest = {
        "format": FORMAT_NAME,
        "format_version": FORMAT_VERSION,
        "id": "org.novalinux.osui",
        "name": "NovaLinux OS UI components",
        "version": VERSION,
        "kind": "bundle",
        "description": "Status bar, keyboard, clipboard, copy/paste selection "
                       "toolbar, gesture, UI core, "
                       "Home Indicator/safe area, central audio volume, "
                       "ringtone/alarm control, media playback volume, "
                       "scrolling and flashlight component libraries for "
                       "NovaLinux apps and QEAF.",
        "architecture": ["arm64"],
        "target": "any",
        "dependencies": deps,
        "members": members,
        "components": [],
        "include_dirs": [],
        "headers": [],
        "libs": [],
        "assets": [],
        "docs": ["README.md"],
        "examples": [],
    }
    entries["manifest.vqe.json"] = (
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n"
    ).encode("utf-8")
    lines = []
    for name in sorted(entries):
        lines.append("%s  %s" % (sha256_bytes(entries[name]), name))
    entries["checksums.sha256"] = ("\n".join(lines) + "\n").encode("ascii")
    path = out_dir / ("novalinux-osui-%s.vqe" % VERSION)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(entries):
            info = zipfile.ZipInfo(name, (2024, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, entries[name])
    return path


def cmd_pack(args):
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    for stale in list(out_dir.glob("*.vqe")) + [out_dir / "SHA256SUMS.txt"]:
        if stale.exists():
            stale.unlink()
    specs = source_specs()
    work = out_dir / "_work"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    written = []
    for spec in specs:
        path, _ = make_package(spec, out_dir, work)
        written.append(path)
        print("packed %-44s %s" % (path.name, manifest_for(spec)["id"]))
    bundle = make_bundle(specs, out_dir)
    written.append(bundle)
    print("packed %-44s org.novalinux.osui" % bundle.name)
    shutil.rmtree(work)
    lines = []
    for path in sorted(written):
        lines.append("%s  %s" % (sha256_file(path), path.name))
    sums_text = "\n".join(lines) + "\n"
    (out_dir / "SHA256SUMS.txt").write_text(sums_text,
                                             encoding="ascii", newline="\n")
    print("wrote %d packages to %s" % (len(written), out_dir))
    if getattr(args, "sync_dir", None):
        sync = Path(args.sync_dir).resolve()
        sync.mkdir(parents=True, exist_ok=True)
        for stale in list(sync.glob("*.vqe")) + [sync / "SHA256SUMS.txt"]:
            if stale.exists():
                stale.unlink()
        for path in written:
            shutil.copy2(path, sync / path.name)
        (sync / "SHA256SUMS.txt").write_text(sums_text,
                                              encoding="ascii", newline="\n")
        print("synced %d packages to %s" % (len(written), sync))


def read_pkg(path):
    with zipfile.ZipFile(path) as z:
        entries = {n: z.read(n) for n in z.namelist()}
    manifest = json.loads(entries["manifest.vqe.json"].decode("utf-8"))
    return entries, manifest


def verify_pkg(path):
    entries, manifest = read_pkg(path)
    sums = {}
    for line in entries["checksums.sha256"].decode("ascii").splitlines():
        if not line.strip():
            continue
        digest, name = line.split("  ", 1)
        sums[name] = digest
    files = set(entries) - {"checksums.sha256"}
    if set(sums) != files:
        raise SystemExit("%s: checksums do not match entries" % path)
    for name, digest in sums.items():
        if sha256_bytes(entries[name]) != digest:
            raise SystemExit("%s: checksum mismatch: %s" % (path, name))
    for field in ("format", "format_version", "id", "name", "version", "kind",
                  "description", "architecture", "target", "dependencies",
                  "components", "include_dirs", "headers", "libs", "assets",
                  "docs", "examples"):
        if field not in manifest:
            raise SystemExit("%s: manifest missing %s" % (path, field))
    if manifest["format"] != FORMAT_NAME or manifest["format_version"] != 1:
        raise SystemExit("%s: bad format/version" % path)
    for h in manifest["headers"]:
        if h not in entries:
            raise SystemExit("%s: missing header %s" % (path, h))
    for lib in manifest["libs"]:
        if lib["path"] not in entries:
            raise SystemExit("%s: missing lib %s" % (path, lib["path"]))
    return manifest


def cmd_verify(args):
    paths = [Path(p) for p in args.packages]
    if not paths:
        paths = sorted(DEFAULT_OUT.glob("*.vqe"))
    for path in paths:
        manifest = verify_pkg(path)
        print("ok %-44s %s %s %s" % (
            path.name, manifest["id"], manifest["version"], manifest["kind"]))


def cmd_list(args):
    for arg in args.packages:
        manifest = verify_pkg(arg)
        print(json.dumps(manifest, indent=2, ensure_ascii=False))


def resolve_into(pkg_path, out_dir):
    out_dir = Path(out_dir).resolve()
    repo = Path(pkg_path).resolve().parent
    index = {}
    order = []
    seen = set()

    def lookup(pid):
        if pid in index:
            return index[pid]
        for f in sorted(repo.glob("*.vqe")):
            try:
                entries, manifest = read_pkg(f)
            except Exception:
                continue
            if manifest.get("id") == pid:
                index[pid] = (entries, manifest)
                return index[pid]
        raise SystemExit("missing dependency %s (repo %s)" % (pid, repo))

    def visit(path):
        entries, manifest = read_pkg(path)
        pid = manifest["id"]
        index[pid] = (entries, manifest)
        # Add bundle members as concrete packages.
        if manifest["kind"] == "bundle":
            for mem in manifest.get("members", []):
                data = entries[mem["path"]]
                import io
                with zipfile.ZipFile(io.BytesIO(data)) as z:
                    m_entries = {n: z.read(n) for n in z.namelist()}
                m_manifest = json.loads(m_entries["manifest.vqe.json"].decode("utf-8"))
                index[m_manifest["id"]] = (m_entries, m_manifest)
        if pid in seen:
            return
        seen.add(pid)
        for dep in manifest["dependencies"]:
            dep_pkg = lookup(dep["id"])
            visit_pkg(dep_pkg)
        order.append(pid)

    def visit_pkg(pair):
        entries, manifest = pair
        pid = manifest["id"]
        if pid in seen:
            return
        seen.add(pid)
        for dep in manifest["dependencies"]:
            visit_pkg(lookup(dep["id"]))
        order.append(pid)

    root_entries, root_manifest = read_pkg(pkg_path)
    index[root_manifest["id"]] = (root_entries, root_manifest)
    if root_manifest["kind"] == "bundle":
        import io
        for mem in root_manifest["members"]:
            with zipfile.ZipFile(io.BytesIO(root_entries[mem["path"]])) as z:
                e = {n: z.read(n) for n in z.namelist()}
            m = json.loads(e["manifest.vqe.json"].decode("utf-8"))
            index[m["id"]] = (e, m)
            visit_pkg((e, m))
        order = []
        # recompute order for all members
        def collect(manifest):
            pid = manifest["id"]
            if pid in order:
                return
            for dep in manifest["dependencies"]:
                e2, m2 = lookup(dep["id"])
                collect(m2)
            order.append(pid)
        for mem in root_manifest["members"]:
            collect(index[mem["id"]][1])
    else:
        # visit root
        def collect_root(manifest):
            pid = manifest["id"]
            if pid in order:
                return
            for dep in manifest["dependencies"]:
                collect_root(lookup(dep["id"])[1])
            order.append(pid)
        collect_root(root_manifest)

    if out_dir.exists():
        if out_dir.is_dir():
            shutil.rmtree(out_dir)
        else:
            out_dir.unlink()
    out_dir.mkdir(parents=True)
    written = {}
    for pid in order:
        entries, manifest = index[pid]
        for name, data in entries.items():
            if name in ("manifest.vqe.json", "checksums.sha256"):
                continue
            if name.startswith("payload/") or name == "README.md":
                continue
            if name in written and written[name][0] != data:
                raise SystemExit("resolve conflict at %s" % name)
            written[name] = (data, pid)
    for name, (data, _pid) in written.items():
        dest = out_dir / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
    packages = [p for p in order if index[p][1]["kind"] != "bundle"]
    include_dirs = ["include"]
    libs = []
    for pid in packages:
        for lib in index[pid][1]["libs"]:
            if lib["path"] not in libs:
                libs.append(lib["path"])
    meta = {
        "format": "vqe-resolve",
        "format_version": 1,
        "root": {"id": root_manifest["id"], "version": root_manifest["version"],
                 "kind": root_manifest["kind"]},
        "packages": [{"id": p, "version": index[p][1]["version"]}
                     for p in packages],
        "include_dirs": include_dirs,
        "libs": libs,
        "system_libs": ["-lm"],
        "assets": [],
        "source_root": str(ROOT),
    }
    (out_dir / "vqe-resolve.json").write_text(
        json.dumps(meta, indent=2) + "\n", encoding="utf-8", newline="\n")
    print("resolved %d packages into %s" % (len(packages), out_dir))
    for p in packages:
        print("  %-28s %s" % (p, index[p][1]["version"]))


def cmd_install_rootfs(args):
    src = Path(args.src).resolve()
    rf = Path(args.rootfs).resolve()
    dst = rf / "usr" / "share" / "vqe"
    dst.mkdir(parents=True, exist_ok=True)
    packages = []
    for path in sorted(src.glob("*.vqe")):
        manifest = verify_pkg(path)
        target = dst / path.name
        shutil.copy2(path, target)
        packages.append({
            "id": manifest["id"],
            "name": manifest["name"],
            "version": manifest["version"],
            "kind": manifest["kind"],
            "file": path.name,
            "sha256": sha256_file(path),
            "size": path.stat().st_size,
            "components": [
                {"name": c["name"], "symbol": c["symbol"], "header": c["header"]}
                for c in manifest.get("components", [])
            ],
        })
    meta = {
        "format": "vqe-install",
        "format_version": 1,
        "root": "/usr/share/vqe",
        "packages": packages,
    }
    (dst / "installed.json").write_text(
        json.dumps(meta, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8", newline="\n")
    print("installed %d .vqe packages into %s" % (len(packages), dst))


def cmd_resolve(args):
    resolve_into(args.package, args.out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd")
    p = sub.add_parser("pack")
    p.add_argument("--out", default=str(DEFAULT_OUT))
    p.add_argument("--sync-dir", default=None,
                   help="also mirror the .vqe files into this directory "
                        "(e.g. VQEAFEngine/libs/novalinux-osui/vqe)")
    p.set_defaults(fn=cmd_pack)
    p = sub.add_parser("verify")
    p.add_argument("packages", nargs="*")
    p.set_defaults(fn=cmd_verify)
    p = sub.add_parser("list")
    p.add_argument("packages", nargs="+")
    p.set_defaults(fn=cmd_list)
    p = sub.add_parser("resolve")
    p.add_argument("package")
    p.add_argument("out")
    p.set_defaults(fn=cmd_resolve)
    p = sub.add_parser("install-rootfs")
    p.add_argument("--src", required=True)
    p.add_argument("--rootfs", required=True)
    p.set_defaults(fn=cmd_install_rootfs)
    args = ap.parse_args(argv)
    if not getattr(args, "fn", None):
        ap.print_help()
        return 2
    args.fn(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
