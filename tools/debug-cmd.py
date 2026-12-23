"""Drive the NovaLinux shell debug channel: write one command at a time.

The shell polls /opt/state/debug/cmd and unlinks it, so commands are written
sequentially with a short gap.  Usage:
    python3 tools/debug-cmd.py "screen lock" "tap 224 1528" ...
"""
import os
import sys
import time

import paramiko

HOST = os.environ.get("PHONE_HOST", "192.168.0.7")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")
CMD_PATH = "/opt/state/debug/cmd"
GAP = float(os.environ.get("DEBUG_GAP", "0.7"))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    client.connect(HOST, username=USER, password=PASS, timeout=25,
                   banner_timeout=25, auth_timeout=25, look_for_keys=False,
                   allow_agent=False)
    for cmd in sys.argv[1:]:
        script = "printf %s > %s" % ("'" + cmd.replace("'", "'\\''") + "'", CMD_PATH)
        stdin, stdout, stderr = client.exec_command(script, timeout=30)
        stdout.channel.recv_exit_status()
        print("sent:", cmd)
        time.sleep(GAP)
    client.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
