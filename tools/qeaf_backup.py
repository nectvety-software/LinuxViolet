#!/usr/bin/env python3
"""Read-only backup of violet boot/recovery/misc partitions over SSH.

Uses /opt/filecat raw stdout (never line-based `read`, which corrupts binary).
Writes byte-for-byte SHA-256 manifest and a concrete restore script.
No partition is modified by this tool.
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

TARGETS = [
    ("boot", "/dev/mmcblk0p76", "/sys/block/mmcblk0/mmcblk0p76/size"),
    ("recovery", "/dev/mmcblk0p77", "/sys/block/mmcblk0/mmcblk0p77/size"),
    ("misc", "/dev/mmcblk0p50", "/sys/block/mmcblk0/mmcblk0p50/size"),
]


def get_raw(client, remote):
    ch = client.get_transport().open_session()
    ch.exec_command("/opt/filecat '%s'" % remote.replace("'", "'\\''"))
    data = bytearray()
    err = bytearray()
    while True:
        while ch.recv_ready():
            data.extend(ch.recv(65536))
        while ch.recv_stderr_ready():
            err.extend(ch.recv_stderr(65536))
        if ch.exit_status_ready() and not ch.recv_ready():
            break
    while ch.recv_ready():
        data.extend(ch.recv(65536))
    while ch.recv_stderr_ready():
        err.extend(ch.recv_stderr(65536))
    rc = ch.recv_exit_status()
    ch.close()
    if rc != 0:
        raise RuntimeError("remote read failed rc=%d stderr=%r" % (rc, bytes(err)))
    return bytes(data), bytes(err).decode(errors="replace").strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True, help="backup directory")
    args = ap.parse_args()
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    client = ssh_exec.connect()
    sha_lines = []
    meta = []
    for name, node, sizepath in TARGETS:
        size_raw, _ = get_raw(client, sizepath)
        sectors = int(size_raw.strip().splitlines()[0])
        expected = sectors * 512
        print("reading %s (%s, %d bytes) ..." % (name, node, expected), flush=True)
        data, banner = get_raw(client, node)
        if len(data) != expected:
            raise RuntimeError("%s: got %d bytes, expected %d (%s)" % (name, len(data), expected, banner))
        digest = hashlib.sha256(data).hexdigest()
        path = os.path.join(out, "%s.img" % name)
        with open(path, "wb") as f:
            f.write(data)
        sha_lines.append("%s  %s.img" % (digest, name))
        meta.append("%s: node=%s sectors=%d bytes=%d sha256=%s" % (name, node, sectors, expected, digest))
        print("  saved %s sha256=%s" % (path, digest), flush=True)
    rc, cmdline = ssh_exec.run(client, "/opt/filecat /proc/cmdline")
    with open(os.path.join(out, "manifest.sha256"), "w", encoding="utf-8") as f:
        f.write("\n".join(sha_lines) + "\n")
    with open(os.path.join(out, "metadata.txt"), "w", encoding="utf-8") as f:
        f.write("device: Xiaomi Redmi Note 7 Pro (violet / SM6150)\n")
        f.write("backup mode: read-only via /opt/filecat\n")
        f.write("\n".join(meta) + "\n")
        f.write("cmdline: " + cmdline.decode(errors="replace").splitlines()[0] + "\n")
    restore = """#!/usr/bin/env bash
# Restore the exact pre-QEAF-baremetal boot partition from this backup.
# Run on PC with the phone in recovery (SSH root@192.168.42.1) or on the running
# system via tools/ssh-exec.py. Requires /usr/bin/nova-flash on the device.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$DIR/../../.." && pwd)"
sha256sum -c "$DIR/manifest.sha256"
python3 - "$DIR" "$REPO" <<'PY'
import importlib.util, os, sys
spec = importlib.util.spec_from_file_location("ssh_exec", os.path.join(sys.argv[2], "tools", "ssh-exec.py"))
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
c = m.connect()
for name, target in [("boot", "boot"), ("recovery", "recovery")]:
    img = os.path.join(sys.argv[1], name + ".img")
    rc, out = m.put(c, img, "/tmp/qeaf-restore-" + name + ".img")
    print("upload", name, "rc=", rc, out.decode(errors='replace')[-200:])
    if rc != 0: raise SystemExit("upload failed")
    rc, out = m.run(c, "/usr/bin/nova-flash /tmp/qeaf-restore-%s.img %s --yes" % (name, target))
    print("restore", name, "rc=", rc, out.decode(errors='replace')[-400:])
    if rc != 0: raise SystemExit("restore failed")
PY
"""
    with open(os.path.join(out, "restore.sh"), "w", encoding="utf-8") as f:
        f.write(restore)
    os.chmod(os.path.join(out, "restore.sh"), 0o755)
    print("BACKUP_OK", out, flush=True)


if __name__ == "__main__":
    main()
