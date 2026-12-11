"""TCP relay: expose the WSL llama-server on the USB (RNDIS) address.

WSL2 forwards Windows localhost -> WSL listeners, but the phone reaches this
PC only through its RNDIS address (192.168.42.2).  This relay listens there
and pipes each connection to 127.0.0.1 (the WSL-forwarded port).

  python tools/ai_relay.py --listen 192.168.42.2:8081 --target 127.0.0.1:8080

Then point the phone at http://192.168.42.2:8081:
  echo 192.168.42.2:8081 > /opt/state/ai_endpoint
"""
import argparse
import socket
import threading


def parse_hp(s):
    host, _, port = s.rpartition(":")
    return host, int(port)


def pump(src, dst):
    try:
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    finally:
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass


def handle(conn, target):
    try:
        up = socket.create_connection(target)
    except OSError as e:
        print("relay: upstream failed:", e, flush=True)
        conn.close()
        return
    a = threading.Thread(target=pump, args=(conn, up), daemon=True)
    b = threading.Thread(target=pump, args=(up, conn), daemon=True)
    a.start()
    b.start()
    a.join()
    b.join()
    conn.close()
    up.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--listen", default="192.168.42.2:8081")
    ap.add_argument("--target", default="127.0.0.1:8080")
    a = ap.parse_args()
    lh, lp = parse_hp(a.listen)
    target = parse_hp(a.target)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((lh, lp))
    srv.listen(8)
    print(f"relay {a.listen} -> {a.target}", flush=True)
    while True:
        conn, addr = srv.accept()
        print("relay: conn from", addr, flush=True)
        threading.Thread(target=handle, args=(conn, target), daemon=True).start()


if __name__ == "__main__":
    main()
