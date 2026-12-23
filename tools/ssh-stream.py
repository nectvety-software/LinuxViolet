"""Stream one local file into a remote command's stdin over SSH.

The NovaLinux recovery image ships no dd/cat/wget, so the flash helper receives
the boot image on stdin: python3 tools/ssh-stream.py '<remote command>' <file>
"""
import os
import sys
import time

import paramiko

HOST = os.environ.get("PHONE_HOST", "192.168.42.1")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")
TIMEOUT = float(os.environ.get("PHONE_CONNECT_TIMEOUT", "30"))


def connect():
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    client.connect(HOST, username=USER, password=PASS, timeout=TIMEOUT,
                   banner_timeout=TIMEOUT, auth_timeout=TIMEOUT,
                   look_for_keys=False, allow_agent=False)
    return client


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    command, path = sys.argv[1], sys.argv[2]
    with open(path, "rb") as fh:
        data = fh.read()
    for attempt in range(4):
        try:
            client = connect()
            stdin, stdout, stderr = client.exec_command(command, timeout=1800)
            view = memoryview(data)
            step = 1 << 20
            for off in range(0, len(data), step):
                stdin.write(view[off:off + step])
                stdin.flush()
            stdin.channel.shutdown_write()
            out = stdout.read().decode("utf-8", "replace")
            err = stderr.read().decode("utf-8", "replace")
            rc = stdout.channel.recv_exit_status()
            client.close()
            sys.stdout.write(out)
            sys.stderr.write(err)
            print("stream rc=%d sent=%d" % (rc, len(data)))
            return 0 if rc == 0 else 1
        except Exception as exc:  # noqa: BLE001
            print("stream attempt %d failed: %s" % (attempt + 1, exc), file=sys.stderr)
            time.sleep(3)
    raise SystemExit("stream failed")


if __name__ == "__main__":
    raise SystemExit(main())
