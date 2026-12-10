"""Static HTTP server for NovaLinux images and the app store.

Serves `out/` (boot/recovery images, `apps/`) to the phone over the RNDIS link.
Recovery expects http://192.168.42.2:8000/boot-novalinux.img and the launcher
expects http://192.168.42.2:8000/apps/index.txt.

    python tools/serve.py                  # 0.0.0.0:8000, serves <repo>/out
    python tools/serve.py --port 9000      # another port
    python tools/serve.py --dir D:/x/out   # another directory

Stop with Ctrl+C. Logs every request with client IP and status.
"""

import argparse
import functools
import http.server
import os
import socket
import sys
import time
from pathlib import Path

for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
DEFAULT_DIR = HERE.parent / "out"

EXTRA_TYPES = {
    ".img": "application/octet-stream",
    ".qeapp": "application/zip",
    ".vqea": "application/zip",
    ".qen": "application/octet-stream",
    ".rgba": "application/octet-stream",
    ".txt": "text/plain; charset=utf-8",
    ".json": "application/json",
}


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        exc = sys.exc_info()[1]
        # busybox wget closes early on --spider/aborted transfers
        if isinstance(exc, (ConnectionResetError, ConnectionAbortedError,
                             BrokenPipeError)):
            return
        super().handle_error(request, client_address)


class Handler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        stamp = time.strftime("%H:%M:%S")
        sys.stdout.write("[%s] %s %s\n" % (stamp, self.client_address[0],
                                           fmt % args))
        sys.stdout.flush()

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def local_addresses():
    addrs = set()
    try:
        host = socket.gethostbyname_ex(socket.gethostname())[2]
        addrs.update(a for a in host if not a.startswith("127."))
    except OSError:
        pass
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.168.42.1", 9))
        addrs.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    return sorted(addrs)


def main():
    parser = argparse.ArgumentParser(description="Serve NovaLinux images/store")
    parser.add_argument("--dir", default=str(DEFAULT_DIR),
                        help="directory to serve (default: <repo>/out)")
    parser.add_argument("--bind", default="0.0.0.0",
                        help="bind address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=8000,
                        help="TCP port (default: 8000)")
    args = parser.parse_args()

    root = Path(args.dir).resolve()
    if not root.is_dir():
        sys.exit("serve: no such directory: %s" % root)

    for ext, mime in EXTRA_TYPES.items():
        http.server.SimpleHTTPRequestHandler.extensions_map[ext] = mime

    handler = functools.partial(Handler, directory=str(root))
    try:
        server = Server((args.bind, args.port), handler)
    except OSError as exc:
        sys.exit("serve: cannot listen on %s:%d (%s)" % (args.bind, args.port, exc))

    print("NovaLinux server")
    print("  directory: %s" % root)
    print("  listening: http://%s:%d/" % (args.bind, args.port))
    for addr in local_addresses():
        print("  address:   http://%s:%d/" % (addr, args.port))
    print("  phone:     http://192.168.42.2:%d/ (RNDIS)" % args.port)
    print("  stop with Ctrl+C")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nserve: stopped")
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
