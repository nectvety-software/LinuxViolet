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


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    mode = sys.argv[1]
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
