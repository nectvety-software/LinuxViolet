#!/bin/bash
# Builds the NetProbe QEAPP (.qeapp, ABI v9) for arm64 and signs it.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
HERE=$ROOT/tools/netprobe/app
OUT=$ROOT/out/native
WORK=${NETPROBE_WORK:-/tmp/netprobe-build}
rm -rf "$WORK"
mkdir -p "$WORK/native/arm64" "$WORK/assets" "$OUT"
python3 "$ROOT/tools/qeaf/make-qen.py" "$HERE/src" "$WORK/native/arm64/app.qen" \
    --abi 9 --arch arm64
cp "$HERE/manifest.json" "$WORK/manifest.json"
cp "$HERE/assets/icon.rgba" "$WORK/assets/icon.rgba"
python3 - "$WORK" "$OUT/netprobe.qeapp" <<'PY'
import os, sys, zipfile
root, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for base, _dirs, files in os.walk(root):
        for f in sorted(files):
            p = os.path.join(base, f)
            z.write(p, os.path.relpath(p, root))
print("wrote", out)
PY
SDK=${VQEAF_SDK:-/mnt/d/desktop-webapps/VQEAFEngine}
if [ -f "$SDK/sdk/cli/qeaf.py" ]; then
    python3 "$SDK/sdk/cli/qeaf.py" validate "$OUT/netprobe.qeapp"
    python3 "$SDK/sdk/cli/qeaf.py" sign "$OUT/netprobe.qeapp"
fi
