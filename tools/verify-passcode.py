"""Headless verification of the NovaLinux passcode + app-lock flows.

Drives /opt/state/debug/cmd, captures frames through the shell's want_frame
hook, and writes PNGs next to out/.  Usage: python3 tools/verify-passcode.py
"""
import base64
import os
import struct
import sys
import time
import zlib

import paramiko

HOST = os.environ.get("PHONE_HOST", "192.168.0.7")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")
OUT = os.environ.get("VERIFY_OUT", "/mnt/d/os-system/LinuxViolet/out")


def connect():
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(HOST, username=USER, password=PASS, timeout=25,
              banner_timeout=25, auth_timeout=25, look_for_keys=False,
              allow_agent=False)
    return c


def run(client, cmd, timeout=60):
    _, out, err = client.exec_command(cmd, timeout=timeout)
    text = out.read().decode("utf-8", "replace")
    out.channel.recv_exit_status()
    return text


def cmd(client, text, gap=0.8):
    """Write one debug command and wait until the shell has consumed it.

    The shell polls and unlinks the command file, so a second write that lands
    before the previous read silently replaces it; waiting for the unlink keeps
    every tap in the sequence.
    """
    run(client, "printf %s > /opt/state/debug/cmd" % ("'" + text + "'"))
    for _ in range(30):
        if "gone" in run(client, "[ -e /opt/state/debug/cmd ] || echo gone"):
            break
        time.sleep(0.1)
    print("cmd:", text)
    time.sleep(gap)


def frame(client, name):
    # frame.ppm is only written when the shell presents, and an unchanged
    # screen is not presented again, so ask for a repaint first.
    run(client, "printf perf > /opt/state/debug/cmd")
    time.sleep(0.4)
    run(client, "printf x > /opt/state/debug/want_frame")
    time.sleep(1.0)
    run(client, "/usr/bin/mediactl shrink /opt/state/debug/frame.ppm /tmp/vf.ppm 4")
    b64 = run(client, "/usr/bin/mediactl b64 /tmp/vf.ppm", timeout=120)
    data = base64.b64decode("".join(b64.split()))
    assert data[:2] == b"P6", data[:8]
    idx = 2
    fields = []
    while len(fields) < 3:
        while data[idx:idx + 1].isspace():
            idx += 1
        start = idx
        while not data[idx:idx + 1].isspace():
            idx += 1
        fields.append(int(data[start:idx]))
    w, h, _ = fields
    idx += 1
    px = data[idx:idx + w * h * 3]
    rows = b"".join(b"\x00" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(rows, 9))
           + chunk(b"IEND", b""))
    path = os.path.join(OUT, name)
    with open(path, "wb") as fh:
        fh.write(png)
    print("frame ->", path, w, h)
    return path


def main():
    c = connect()
    print(run(c, "if [ -e /opt/state/pin_sha256 ]; then echo PIN=set; else echo PIN=none; fi").strip())
    cmd(c, "screen lock")
    frame(c, "verify-1-lock.png")
    for xy in ("tap 228 1528", "tap 776 1308", "tap 500 1304", "tap 228 1304"):
        cmd(c, xy, 0.6)
    time.sleep(1.0)
    frame(c, "verify-2-unlocked.png")
    cmd(c, "tap 932 1172", 1.5)
    time.sleep(1.5)
    frame(c, "verify-3-appgate.png")
    c.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
