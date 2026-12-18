"""Forward a local TCP port to a port on the NovaLinux phone over SSH.

Usage: python tools/ssh_fwd.py [--port 18080] [--rport 8080]
"""
import argparse
import select
import socket
import sys
import threading

import paramiko


def pump(a, b):
    try:
        while True:
            r, _, _ = select.select([a, b], [], [], 60)
            if not r:
                continue
            for s in r:
                d = s.recv(65536)
                if not d:
                    return
                (b if s is a else a).sendall(d)
    except OSError:
        pass
    finally:
        for s in (a, b):
            try:
                s.close()
            except OSError:
                pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="192.168.42.1")
    ap.add_argument("--port", type=int, default=18080)
    ap.add_argument("--rhost", default="127.0.0.1")
    ap.add_argument("--rport", type=int, default=8080)
    a = ap.parse_args()
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(a.host, 22, "root", "novalinux", timeout=15)
    tr = c.get_transport()
    tr.set_keepalive(30)
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("127.0.0.1", a.port))
    ls.listen(16)
    print(f"fwd 127.0.0.1:{a.port} -> {a.rhost}:{a.rport}", flush=True)
    while True:
        s, addr = ls.accept()
        try:
            ch = tr.open_channel("direct-tcpip", (a.rhost, a.rport), addr)
        except Exception as e:
            print("open_channel failed:", e, flush=True)
            s.close()
            continue
        threading.Thread(target=pump, args=(s, ch), daemon=True).start()


if __name__ == "__main__":
    sys.exit(main())
