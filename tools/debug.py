"""USB debugging for the NovaLinux phone: capture the screen and inject
input over the USB link (SSH).

  python tools/debug.py screen [out.png]      capture -> PNG (default out/screen.png)
  python tools/debug.py tap X Y
  python tools/debug.py swipe up|down|left|right|home|recents|back|notif
  python tools/debug.py text "hello"
  python tools/debug.py key CODE
  python tools/debug.py space 0|1|2
  python tools/debug.py launch INDEX
  python tools/debug.py kbtext [out.txt]      composed keyboard text (UTF-8)

The launcher polls /opt/state/debug/cmd (one command per file) and writes
/opt/state/debug/frame.ppm when /opt/state/debug/want_frame appears.
"""

import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DBG = "/opt/state/debug"


def ssh(*args):
    return subprocess.run([sys.executable, str(ROOT / "ssh-exec.py"), *args],
                          capture_output=True, text=True)


def run(cmd):
    r = ssh("run", cmd)
    if r.returncode != 0:
        sys.stderr.write(r.stdout or "")
    return r


def send(line):
    run(f"mkdir -p {DBG}")
    with tempfile.NamedTemporaryFile("w", suffix=".cmd", delete=False,
                                    newline="\n") as f:
        f.write(line + "\n")
        tmp = f.name
    try:
        ssh("put", tmp, DBG + "/cmd")
    finally:
        os.unlink(tmp)


def screen(out="out/screen.png"):
    run(f"mkdir -p {DBG}; touch {DBG}/want_frame")
    for _ in range(120):
        r = run(f"[ -e {DBG}/want_frame ] || echo done")
        if "done" in (r.stdout or ""):
            break
        time.sleep(0.1)
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    ppm = out.with_suffix(".ppm")
    ssh("get", DBG + "/frame.ppm", str(ppm))
    subprocess.run([sys.executable, str(ROOT / "qeaf" / "ppm2png.py"),
                    str(ppm), str(out)], check=False)


def kbtext(out="out/kb_text.txt"):
    send("kbtext")
    time.sleep(0.3)
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    ssh("get", DBG + "/kb_text.txt", str(out))
    text = out.read_text(encoding="utf-8").splitlines()
    text = text[0] if text else ""
    try:
        print(text)
    except UnicodeEncodeError:   # consoles that cannot show the marks
        print(text.encode("utf-8").hex(" "))


def main():
    a = sys.argv[1:]
    if not a:
        raise SystemExit(__doc__)
    cmd = a[0]
    if cmd == "screen":
        screen(a[1] if len(a) > 1 else "out/screen.png")
    elif cmd == "kbtext":
        kbtext(a[1] if len(a) > 1 else "out/kb_text.txt")
    elif cmd == "tap" and len(a) == 3:
        send(f"tap {a[1]} {a[2]}")
    elif cmd == "swipe" and len(a) == 2:
        send(f"swipe {a[1]}")
    elif cmd == "text" and len(a) == 2:
        send(f"text {a[1]}")
    elif cmd == "key" and len(a) == 2:
        send(f"key {a[1]}")
    elif cmd == "space" and len(a) == 2:
        send(f"space {a[1]}")
    elif cmd == "launch" and len(a) == 2:
        send(f"launch {a[1]}")
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
