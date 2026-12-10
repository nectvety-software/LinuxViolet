"""Append an extracted QEAPP directory to qeaf-run, AppImage style.

    python3 qeaf-bundle.py --runtime qeaf-run --app <app-dir> -o Hello.vqea-run

The output is the runtime ELF with a tar.gz payload and a 32-byte footer:

    magic "QEAFBNDL" | u64 offset | u64 length | u32 crc32 | u32 zero

qeaf-run detects the footer, extracts the payload with busybox tar into /tmp
and runs it. The bundle is a single executable file with no installer.
"""

import argparse
import io
import struct
import tarfile
import zlib
from pathlib import Path

FOOTER = struct.Struct("<8sQQII")
MAGIC = b"QEAFBNDL"


def make_payload(app_dir):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.GNU_FORMAT) as tar:
        for path in sorted(Path(app_dir).rglob("*")):
            if path.is_file():
                tar.add(path, arcname=path.relative_to(app_dir).as_posix())
    return buf.getvalue()


def bundle(runtime, app_dir, output):
    runtime = Path(runtime).read_bytes()
    payload = make_payload(app_dir)
    offset = len(runtime)
    footer = FOOTER.pack(MAGIC, offset, len(payload), zlib.crc32(payload), 0)
    out = Path(output)
    out.write_bytes(runtime + payload + footer)
    out.chmod(0o755)
    print("bundle: %s (%d bytes, payload %d bytes)"
          % (out, offset + len(payload) + FOOTER.size, len(payload)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runtime", required=True)
    ap.add_argument("--app", required=True)
    ap.add_argument("-o", "--output", required=True)
    args = ap.parse_args()
    bundle(args.runtime, args.app, args.output)


if __name__ == "__main__":
    main()
