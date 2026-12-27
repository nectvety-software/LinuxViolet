#!/usr/bin/env python3
"""Build the embedded uncompressed newc CPIO rootfs for QEAF UI (`nova-shell`).

Packs the unmodified prebuilt old-Linux userspace binary, fonts, wallpaper, VQE
assets, state seeds (OOBE already completed) and preinstalled .qeapp apps into
`kernel-qeaf/ui-rootfs.cpio` plus a tiny dummy initramfs for the Android header v2.

Pure Python stdlib; runs inside WSL where /root/build/rootfs and packages exist.
"""
import json
import os
import sys
import zipfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ROOTFS = "/root/build/rootfs"
OUT_CPIO = os.path.join(ROOT, "kernel-qeaf", "ui-rootfs.cpio")
DUMMY_DIR = os.path.join(ROOT, "out", "ui")
DUMMY_INITRD = os.path.join(DUMMY_DIR, "dummy-initramfs.cpio")

S_IFREG = 0o100000
S_IFDIR = 0o040000

FILES = {}
DIRS = {
    "usr", "usr/bin", "usr/share", "usr/share/fonts", "usr/share/wallpapers",
    "usr/share/vqe", "etc", "opt", "opt/state", "opt/state/preload", "opt/apps",
    "engine", "engine/fonts",
}


def add_file(name, data, mode=0o644):
    name = name.strip("/")
    FILES[name] = (data, S_IFREG | mode)


def add_bytes_file(path, name, mode=0o644):
    with open(path, "rb") as f:
        add_file(name, f.read(), mode)


def synth_icon(name):
    # Deterministic colored 64x64 BGRA tile with simple white border accent.
    h = 0
    for ch in name:
        h = (h * 131 + ord(ch)) & 0xffff
    r = 64 + (h & 0x7f)
    g = 80 + ((h >> 4) & 0x6f)
    b = 120 + ((h >> 9) & 0x3f)
    px = bytearray()
    for y in range(64):
        for x in range(64):
            edge = x < 3 or y < 3 or x >= 61 or y >= 61
            if edge:
                px += bytes((240, 240, 240, 255))
            else:
                shade = 1.0 - (0.18 * y / 64.0)
                px += bytes((int(b * shade), int(g * shade), int(r * shade), 255))
    return bytes(px)


def pack_app(pkg_path, marker_name):
    with zipfile.ZipFile(pkg_path, "r") as z:
        manifest = json.loads(z.read("manifest.json").decode("utf-8"))
        app_id = manifest.get("id") or manifest.get("app_id")
        assert app_id and "/" not in app_id, "invalid app id %r in %s" % (app_id, pkg_path)
        ver = str(manifest.get("version", "1.0.0"))
        name = str(manifest.get("name", app_id))
        base = "opt/apps/" + app_id
        DIRS.add("opt/apps")
        DIRS.add(base)
        for entry in z.namelist():
            if entry.endswith("/") or entry.startswith("/") or ".." in entry.split("/"):
                continue
            rel = entry
            data = z.read(entry)
            mode = 0o755 if rel.endswith(".sh") or rel.endswith(".so") or rel == "native/arm64/app.qen" else 0o644
            add_file(base + "/" + rel, data, mode)
            parts = (base + "/" + rel).split("/")[:-1]
            cur = ""
            for p in parts:
                cur = p if not cur else cur + "/" + p
                DIRS.add(cur)
        if not ("opt/apps/%s/assets/icon.rgba" % app_id in FILES):
            add_file(base + "/assets/icon.rgba", synth_icon(name), 0o644)
            DIRS.add(base + "/assets")
        # Match qeaf-install conventions: run.sh + app.conf + .qeaf-install.
        run_sh = b'#!/bin/sh\nexec /usr/bin/qeaf-run "$(cd "$(dirname "$0")" && pwd)"\n'
        add_file(base + "/run.sh", run_sh, 0o755)
        icon_char = (name[:1] or "A")
        conf = ("NAME=%s\nEXEC=run.sh\nICON=%s\nVERSION=%s\n" % (name, icon_char, ver)).encode("utf-8")
        add_file(base + "/app.conf", conf, 0o644)
        install_meta = ("version=%s\nname=%s\nid=%s\nsystem=1\n" % (ver, name, app_id)).encode("utf-8")
        add_file(base + "/.qeaf-install", install_meta, 0o644)
        marker = ("%s\n%s\n" % (ver, marker_name)).encode("utf-8")
        add_file("opt/state/preload/" + app_id, marker, 0o644)
        DIRS.add("opt/state/preload")
        print("packed app %-28s version=%-8s from %s" % (app_id, ver, os.path.basename(pkg_path)))


def newc_entry(ino, name, mode, data):
    nb = name.encode("utf-8") + b"\0"
    hdr = b"070701" + b"".join(b"%08x" % v for v in (
        ino & 0xffffffff, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(nb), 0,
    ))
    out = hdr + nb
    out += b"\0" * ((-len(out)) % 4)
    out += data
    out += b"\0" * ((-len(out)) % 4)
    return out


def build_cpio():
    out = bytearray()
    ino = 1
    for d in sorted(DIRS):
        out += newc_entry(ino, d, S_IFDIR | 0o755, b"")
        ino += 1
    for name in sorted(FILES):
        data, mode = FILES[name]
        out += newc_entry(ino, name, mode, data)
        ino += 1
    out += newc_entry(0, "TRAILER!!!", 0, b"")
    out += b"\0" * ((-len(out)) % 512)
    return bytes(out)


def main():
    # Core userspace binaries (unmodified prebuilt).
    add_bytes_file(os.path.join(ROOTFS, "usr/bin/nova-shell"), "usr/bin/nova-shell", 0o755)
    qrun = os.path.join(ROOTFS, "usr/bin/qeaf-run")
    if os.path.exists(qrun):
        add_bytes_file(qrun, "usr/bin/qeaf-run", 0o755)

    # Fonts (all 5 shipped fonts).
    fdir = os.path.join(ROOTFS, "usr/share/fonts")
    for fn in sorted(os.listdir(fdir)):
        if fn.endswith((".ttf", ".otf", ".ttc")):
            add_bytes_file(os.path.join(fdir, fn), "usr/share/fonts/" + fn, 0o644)
    # VQG skin default relative lookup ("engine/fonts/Montserrat-Medium.ttf").
    add_bytes_file(os.path.join(fdir, "Montserrat-Medium.ttf"),
                   "engine/fonts/Montserrat-Medium.ttf", 0o644)

    # Wallpaper + state copies so shell picks immediately without decode fallback.
    wp = os.path.join(ROOTFS, "usr/share/wallpapers/nova.jpg")
    add_bytes_file(wp, "usr/share/wallpapers/nova.jpg", 0o644)
    with open(wp, "rb") as f:
        wdata = f.read()
    add_file("opt/state/wallpaper.jpg", wdata, 0o644)
    add_file("opt/state/lock_wallpaper.jpg", wdata, 0o644)

    # VQE archives + installed.json.
    vdir = os.path.join(ROOTFS, "usr/share/vqe")
    if os.path.isdir(vdir):
        for fn in sorted(os.listdir(vdir)):
            p = os.path.join(vdir, fn)
            if os.path.isfile(p):
                add_bytes_file(p, "usr/share/vqe/" + fn, 0o644)

    # Optional UI config + state seeds.
    conf = os.path.join(ROOTFS, "etc/nova-ui.conf")
    if os.path.exists(conf):
        add_bytes_file(conf, "etc/nova-ui.conf", 0o644)
    add_file("opt/state/oobe_done", b"1\n", 0o644)
    add_file("opt/state/brightness", b"2048\n", 0o644)
    add_file("opt/state/time24", b"1\n", 0o644)
    add_file("opt/state/tz", b"ICT-7\n", 0o644)
    add_file("opt/state/screentimeout", b"600\n", 0o644)

    # Preinstalled .qeapp packages (preload + Code Editor + NetProbe).
    pre = os.path.join(ROOTFS, "usr/share/qeaf/preload")
    pkgs = []
    if os.path.isdir(pre):
        for fn in sorted(os.listdir(pre)):
            if fn.endswith(".qeapp"):
                pkgs.append(os.path.join(pre, fn))
    extra = [
        os.path.join(ROOT, "out/codeeditor-arm64/build/releases/codeeditor-qeapp.qeapp"),
        os.path.join(ROOT, "out/native/netprobe.qeapp"),
    ]
    for p in extra:
        if os.path.exists(p):
            pkgs.append(p)
    seen = set()
    for p in pkgs:
        marker = os.path.basename(p)
        if marker in seen:
            continue
        seen.add(marker)
        pack_app(p, marker)

    os.makedirs(os.path.dirname(OUT_CPIO), exist_ok=True)
    blob = build_cpio()
    with open(OUT_CPIO, "wb") as f:
        f.write(blob)

    # Tiny dummy initramfs (TRAILER-only, 512-byte padded) loaded far from kernel.
    os.makedirs(DUMMY_DIR, exist_ok=True)
    dummy = bytearray(newc_entry(0, "TRAILER!!!", 0, b""))
    dummy += b"\0" * ((-len(dummy)) % 512)
    with open(DUMMY_INITRD, "wb") as f:
        f.write(dummy)

    print("UI CPIO written: %s (%d bytes, %d files, %d dirs)" %
          (OUT_CPIO, len(blob), len(FILES), len(DIRS)))
    print("Dummy initramfs: %s (%d bytes)" % (DUMMY_INITRD, len(dummy)))


if __name__ == "__main__":
    main()
