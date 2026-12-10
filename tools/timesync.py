"""Set the NovaLinux phone clock over the USB link (SSH).

  python tools/timesync.py

The phone RTC reads 1970, so HTTPS fails until the clock is right. This sets
the clock from the PC and stores it in /opt/state/time, which init restores
on every boot.
"""

import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent


def main():
    stamp = time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime())
    cmd = (f"date -u -s '{stamp}'; "
           "date -u +'%Y-%m-%d %H:%M:%S' > /opt/state/time; cat /opt/state/time")
    r = subprocess.run([sys.executable, str(ROOT / "ssh-exec.py"), "run", cmd],
                       capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    if r.returncode != 0:
        sys.stderr.write(r.stderr)
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
