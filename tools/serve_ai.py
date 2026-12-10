"""Local AI endpoint for the NovaLinux assistant app.

Two modes:

  # serve the real model with llama.cpp (once installed)
  python tools/serve_ai.py --llama C:\\llama\\llama-server.exe ^
      --model D:\\UAGet\\model\\Spark-X2.6-4B-abliterated-BF16.gguf

  # mock endpoint for testing the phone UI without a model
  python tools/serve_ai.py --mock

The phone talks to http://<pc-ip>:8080/v1/chat/completions (endpoint stored in
/opt/state/ai_endpoint, default 192.168.42.2:8080).
"""
import argparse
import json
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer


class Mock(BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(n).decode("utf-8", "replace")
        try:
            req = json.loads(raw)
            msg = req["messages"][-1]["content"]
        except Exception:
            msg = raw[:80]
        if "hostname" in msg:
            reply = "Reading it now.\n[READ /etc/hostname]"
        elif "date" in msg or "time" in msg:
            reply = "Checking the clock.\n[EXEC date]"
        elif "note" in msg:
            reply = "Saving a note.\n[WRITE /opt/state/ai-note.txt]\nhello from the assistant\n[END]"
        else:
            reply = ("Mock reply from the PC endpoint. Try asking for the "
                     "hostname, the date, or a note.")
        body = json.dumps({
            "choices": [{"message": {"role": "assistant", "content": reply}}],
        }).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt, *args):
        sys.stderr.write("mock: " + (fmt % args) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mock", action="store_true")
    ap.add_argument("--llama")
    ap.add_argument("--model")
    ap.add_argument("--port", type=int, default=8080)
    a = ap.parse_args()
    if a.llama:
        cmd = [a.llama, "--host", "0.0.0.0", "--port", str(a.port)]
        if a.model:
            cmd += ["-m", a.model]
        print("running:", " ".join(cmd))
        return subprocess.call(cmd)
    print(f"mock AI endpoint on 0.0.0.0:{a.port} (/v1/chat/completions)")
    HTTPServer(("0.0.0.0", a.port), Mock).serve_forever()
    return 0


if __name__ == "__main__":
    sys.exit(main())
