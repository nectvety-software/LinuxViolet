#!/usr/bin/env python3
"""Flash a QEAF boot image to /dev/mmcblk0p76 through native recovery SSH.

Only touches `boot` (p76) via /usr/bin/nova-flash on the device; never writes
xbl, abl, vbmeta, modem, persist or recovery. Requires the phone to be in
recovery (Volume Up + Power, SSH root@192.168.42.1 / novalinux).

  python tools/qeaf_flash.py out/boot-qeaf.img [--reboot]
"""

import argparse
import hashlib
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ssh_exec", os.path.join(HERE, "ssh-exec.py"))
ssh_exec = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ssh_exec)

REMOTE = "/tmp/qeaf-boot.img"


def read_raw(client, remote):
    """Binary-safe read through native recovery's /opt/filecat (no coreutils)."""
    ch = client.get_transport().open_session()
    ch.exec_command("/opt/filecat '%s'" % remote.replace("'", "'\\''"))
    data = bytearray()
    while True:
        while ch.recv_ready():
            data.extend(ch.recv(65536))
        if ch.exit_status_ready() and not ch.recv_ready():
            break
    while ch.recv_ready():
        data.extend(ch.recv(65536))
    rc = ch.recv_exit_status()
    ch.close()
    if rc != 0:
        raise RuntimeError("remote read %s failed rc=%d" % (remote, rc))
    return bytes(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image", help="local boot image")
    ap.add_argument("--expect-sha256", default="", help="abort if local image differs")
    ap.add_argument("--reboot", action="store_true", help="reboot into the flashed boot image")
    ap.add_argument("--chunk", type=int, default=65536, help="upload part size (default 64 KiB)")
    args = ap.parse_args()

    data = open(args.image, "rb").read()
    digest = hashlib.sha256(data).hexdigest()
    if args.expect_sha256 and digest != args.expect_sha256.lower():
        raise SystemExit("sha256 mismatch: %s != %s" % (digest, args.expect_sha256.lower()))
    print("local %s size=%d sha256=%s" % (args.image, len(data), digest), flush=True)

    client = ssh_exec.connect()
    try:
        rc, out = ssh_exec.run(client, "test -x /usr/bin/nova-flash && echo NOVA_FLASH_READY")
        text = out.decode(errors="replace").strip()
        print("device:", text, flush=True)
        if rc != 0 or "NOVA_FLASH_READY" not in text:
            raise SystemExit("device is not in native recovery with nova-flash")
    finally:
        client.close()

    print("uploading via retryable octal parts ...", flush=True)
    ssh_exec.push(args.image, REMOTE, chunk_bytes=args.chunk)

    client = ssh_exec.connect()
    try:
        got = read_raw(client, REMOTE)
        got_digest = hashlib.sha256(got).hexdigest()
        print("uploaded sha256=%s len=%d" % (got_digest, len(got)), flush=True)
        if got != data:
            raise SystemExit("upload verification FAILED (expected %s, got %s)" % (digest, got_digest))
        rc, out = ssh_exec.run(client, "/usr/bin/nova-flash %s boot --yes" % REMOTE)
        text = out.decode(errors="replace").strip()
        print(text[-500:], flush=True)
        if rc != 0 or "VERIFIED" not in text:
            raise SystemExit("nova-flash failed rc=%d" % rc)
        on_disk = read_raw(client, "/dev/mmcblk0p76")[:len(data)]
        if on_disk != data:
            raise SystemExit("boot partition readback differs from local image")
        print("boot p76 readback matches local sha256=%s" % digest, flush=True)
        if args.reboot:
            ssh_exec.run(client, "sync; echo b > /proc/sysrq-trigger")
            print("reboot requested", flush=True)
    finally:
        client.close()
    print("FLASH_OK sha256=%s" % digest, flush=True)


if __name__ == "__main__":
    main()
