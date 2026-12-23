"""Minimal paramiko driver for the NovaLinux phone.

  python ssh-exec.py run "<shell command>"
  python ssh-exec.py put <local> <remote>
  python ssh-exec.py get <remote> <local>

Target defaults to root@192.168.42.1 (password novalinux), override with
PHONE_HOST / PHONE_PASS environment variables. No SFTP on dropbear, so
transfers stream over exec channels.
"""

import os
import sys
import time

import paramiko

HOST = os.environ.get("PHONE_HOST", "192.168.42.1")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")


def connect():
    boot = float(os.environ.get("PHONE_CONNECT_TIMEOUT", "15"))
    tries = int(os.environ.get("PHONE_RETRIES", "4"))
    last = None
    for attempt in range(tries):
        client = paramiko.SSHClient()
        client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        try:
            client.connect(HOST, username=USER, password=PASS, timeout=boot,
                           banner_timeout=boot, auth_timeout=boot)
            return client
        except Exception as exc:
            last = exc
            client.close()
            if attempt + 1 < tries:
                time.sleep(3)
    raise last


def run(client, command):
    chan = client.get_transport().open_session()
    chan.set_combine_stderr(True)
    chan.exec_command(command)
    out = b""
    while True:
        if chan.recv_ready():
            out += chan.recv(65536)
        if chan.exit_status_ready() and not chan.recv_ready():
            break
    while chan.recv_ready():
        out += chan.recv(65536)
    rc = chan.recv_exit_status()
    chan.close()
    return rc, out


def put(client, local, remote):
    data = open(local, "rb").read()
    chan = client.get_transport().open_session()
    # Native NovaLinux intentionally has no `cat`. Keep the receiver to
    # POSIX shell builtins: send each byte as a fixed-width octal escape and
    # decode it with printf %b. The channel remains streaming and supports
    # large artifacts without putting their contents in the exec argument.
    quoted_remote = "'" + remote.replace("'", "'\\''") + "'"
    chan.exec_command(
        'while IFS= read -r line; do printf \'%b\' "$line"; done > '
        + quoted_remote
    )
    for off in range(0, len(data), 1024):
        chunk = data[off:off + 1024]
        line = "".join("\\%03o" % b for b in chunk).encode("ascii") + b"\n"
        chan.sendall(line)
    chan.shutdown_write()
    rc = chan.recv_exit_status()
    chan.close()
    return rc


def get(client, remote, local):
    chan = client.get_transport().open_session()
    quoted = "'" + remote.replace("'", "'\\''") + "'"
    chan.exec_command(
        'while IFS= read -r l; do printf \'%s\\n\' "$l"; done < ' + quoted)
    os.makedirs(os.path.dirname(os.path.abspath(local)), exist_ok=True)
    part = "%s.part.%d" % (local, os.getpid())
    with open(part, "wb") as dst:
        while True:
            if chan.recv_ready():
                dst.write(chan.recv(65536))
                continue
            if chan.exit_status_ready():
                break
            time.sleep(0.01)
    rc = chan.recv_exit_status()
    chan.close()
    if rc == 0:
        os.replace(part, local)
    else:
        try:
            os.remove(part)
        except FileNotFoundError:
            pass
    return rc


def push(local, remote, chunk_bytes=16384, tries=6):
    """Upload a binary in independently retryable octal text parts.

    Dropbear on the phone drops long sessions, so a single 44 MB stream never
    finishes.  Each part is written to its own file and decoded with shell
    builtins at the end, which keeps every SSH session short and makes a
    retried part idempotent.
    """
    data = open(local, "rb").read()
    # Include the payload size in the part prefix: the phone has no rm, so a
    # shorter upload after a longer one would otherwise append stale parts and
    # assemble a corrupt binary.
    base = "%s.oct%d" % (remote, len(data))
    parts = [data[off:off + chunk_bytes] for off in range(0, len(data), chunk_bytes)]
    text_dir = os.path.join("/tmp", "novapush-%d" % os.getpid())
    os.makedirs(text_dir, exist_ok=True)
    for i, part in enumerate(parts):
        part_path = "%s.%03d" % (base, i)
        text_path = os.path.join(text_dir, "p%03d" % i)
        with open(text_path, "wb") as fh:
            for off in range(0, len(part), 1024):
                fh.write(b"".join(b"\\%03o" % b for b in part[off:off + 1024]) + b"\n")
        for attempt in range(tries):
            try:
                client = connect()
                try:
                    rc = put(client, text_path, part_path)
                finally:
                    client.close()
                if rc == 0:
                    break
            except Exception:
                pass
            if attempt + 1 == tries:
                raise SystemExit("push: part %d/%d failed" % (i + 1, len(parts)))
            time.sleep(2)
        print("push: part %d/%d (%d bytes)" % (i + 1, len(parts), len(part)))
    quoted_remote = "'" + remote.replace("'", "'\\''") + "'"
    quoted_base = "'" + base.replace("'", "'\\''") + "'"
    assemble = (
        'for f in %s.*; do while IFS= read -r l; do printf \'%%b\' "$l"; '
        'done < "$f"; done > %s' % (quoted_base, quoted_remote)
    )
    for attempt in range(tries):
        try:
            client = connect()
            try:
                rc, out = run(client, assemble)
            finally:
                client.close()
            if rc == 0:
                return 0
        except Exception:
            pass
        time.sleep(2)
    raise SystemExit("push: assemble failed")


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    mode = sys.argv[1]
    if mode == "push":
        chunk = int(os.environ.get("PHONE_CHUNK", "16384"))
        raise SystemExit(push(sys.argv[2], sys.argv[3], chunk))
    client = connect()
    try:
        if mode == "run":
            rc, out = run(client, sys.argv[2])
            try:
                sys.stdout.write(out.decode("utf-8", "replace"))
            except UnicodeEncodeError:
                sys.stdout.write(out.decode("utf-8", "replace")
                                 .encode("ascii", "replace").decode("ascii"))
            raise SystemExit(rc)
        if mode == "put":
            rc = put(client, sys.argv[2], sys.argv[3])
            print("put %s -> %s rc=%d" % (sys.argv[2], sys.argv[3], rc))
            raise SystemExit(rc)
        if mode == "get":
            rc = get(client, sys.argv[2], sys.argv[3])
            print("get %s -> %s rc=%d" % (sys.argv[2], sys.argv[3], rc))
            raise SystemExit(rc)
        raise SystemExit(__doc__)
    finally:
        client.close()


if __name__ == "__main__":
    main()
