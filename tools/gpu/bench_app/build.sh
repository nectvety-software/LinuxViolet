#!/bin/bash
# Builds the GPU Lab benchmark .qeapp for arm64 and drops it in out/native.
# Uses the OS-side QEAF compiler (make-qen.py), no SDK toolchain needed.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
HERE=$ROOT/tools/gpu/bench_app
OUT=$ROOT/out/native
WORK=/tmp/gpulab-build
rm -rf "$WORK"
mkdir -p "$WORK/native/arm64" "$OUT"
python3 "$ROOT/tools/qeaf/make-qen.py" "$HERE/src" "$WORK/native/arm64/app.qen" \
    --abi 10 --arch arm64
cp "$HERE/manifest.json" "$WORK/manifest.json"
python3 - "$WORK" "$OUT/gpulab.qeapp" <<'PY'
import os, sys, zipfile
root, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for base, _dirs, files in os.walk(root):
        for f in sorted(files):
            p = os.path.join(base, f)
            z.write(p, os.path.relpath(p, root))
print("wrote", out)
PY
