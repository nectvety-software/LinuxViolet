#!/bin/bash
# Builds the ABI v12 GPU acceptance probe .qeapp for arm64.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
HERE=$ROOT/tools/gpu/api12_app
OUT=$ROOT/out/native
WORK=/tmp/gputest-build
rm -rf "$WORK"
mkdir -p "$WORK/native/arm64" "$OUT"
python3 "$ROOT/tools/qeaf/make-qen.py" "$HERE/src" "$WORK/native/arm64/app.qen" \
    --abi 12 --arch arm64
cp "$HERE/manifest.json" "$WORK/manifest.json"
python3 - "$WORK" "$OUT/gputest.qeapp" <<'PY'
import os, sys, zipfile
root, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for base, _dirs, files in os.walk(root):
        for f in sorted(files):
            p = os.path.join(base, f)
            z.write(p, os.path.relpath(p, root))
print("wrote", out)
PY
cd /mnt/d/desktop-webapps/VQEAFEngine && python3 sdk/cli/qeaf.py sign "$OUT/gputest.qeapp"
