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

import paramiko

HOST = os.environ.get("PHONE_HOST", "192.168.42.1")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")


def connect():
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    client.connect(HOST, username=USER, password=PASS, timeout=15,
                   banner_timeout=15, auth_timeout=15)
    return client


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
    chan.exec_command("cat > '%s'" % remote)
    view = memoryview(data)
    sent = 0
    while sent < len(view):
        if chan.closed or chan.exit_status_ready():
            raise SystemExit("put: remote closed the channel after %d bytes" % sent)
        n = chan.send(view[sent:sent + 32768])
        if n <= 0:
            break
        sent += n
    chan.shutdown_write()
    rc = chan.recv_exit_status()
    chan.close()
    return rc


def get(client, remote, local):
    rc, out = run(client, "cat '%s'" % remote)
    if rc != 0:
        return rc
    open(local, "wb").write(out)
    return 0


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
