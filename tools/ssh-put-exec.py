#!/usr/bin/env python3
"""Push a file over SFTP and mark it executable (0755).

NovaLinux has no chmod, so mode must be set by the SFTP server itself.

  PHONE_HOST=192.168.0.7 python3 tools/ssh-put-exec.py <local> <remote>
"""
import os
import sys

import paramiko


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    host = os.environ.get("PHONE_HOST", "192.168.0.7")
    port = int(os.environ.get("PHONE_PORT", "22"))
    user = os.environ.get("PHONE_USER", "root")
    password = os.environ.get("PHONE_PASS", "novalinux")
    local, remote = sys.argv[1], sys.argv[2]
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    client.connect(host, port=port, username=user, password=password,
                   allow_agent=False, look_for_keys=False, timeout=20)
    sftp = client.open_sftp()
    sftp.put(local, remote)
    sftp.chmod(remote, 0o755)
    st = sftp.stat(remote)
    print("put %s -> %s mode=%o size=%d" % (local, remote, st.st_mode & 0o777,
                                            st.st_size))
    sftp.close()
    client.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
