#!/bin/bash
# Host tests for the real camera Face ID pipeline (no camera hardware needed).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=/tmp/nova-faceid-host
gcc -O2 -Wall -Wextra -std=gnu11 \
    -I "$ROOT/tools/faceid" -I "$ROOT/tools/camera" \
    "$ROOT/tools/faceid/faceid.c" \
    "$ROOT/tools/faceid/faceid_cli.c" \
    "$ROOT/tools/camera/cam.c" \
    "$ROOT/tools/faceid/test_main.c" \
    -lm -o "$OUT" 2>/tmp/nova-faceid-host-build.log

"$OUT" selftest | tee /tmp/nova-faceid-selftest.log
grep -q '^FACEID_SELFTEST_PASS' /tmp/nova-faceid-selftest.log
if "$OUT" status >/dev/null 2>&1; then
    echo "unexpected camera provider on host" >&2
    exit 1
fi

TMP=$(mktemp -d /tmp/faceid-test-XXXXXX)
trap 'rm -rf "$TMP"' EXIT

python3 - "$TMP" <<'PY'
import sys, random, pathlib

out = pathlib.Path(sys.argv[1])
W, H = 320, 240

def ellipse(buf, cx, cy, rx, ry, col):
    for y in range(max(0, cy-ry), min(H, cy+ry+1)):
        for x in range(max(0, cx-rx), min(W, cx+rx+1)):
            dx, dy = x - cx, y - cy
            if dx*dx*ry*ry + dy*dy*rx*rx <= rx*rx*ry*ry:
                i = (y*W + x)*3
                buf[i:i+3] = bytes(col)

def rect(buf, x0, y0, x1, y1, col):
    for y in range(max(0, y0), min(H, y1)):
        for x in range(max(0, x0), min(W, x1)):
            i = (y*W + x)*3
            buf[i:i+3] = bytes(col)

def make(variant, frame):
    rnd = random.Random(0x12345678 + variant*100 + frame)
    buf = bytearray(W*H*3)
    for y in range(H):
        for x in range(W):
            v = (x*3 + y)//17
            if variant == 0:
                col = (22 + v % 12, 38 + v % 16, 58 + v % 18)
            else:
                col = (42 + v % 12, 42 + v % 10, 30 + v % 12)
            i = (y*W + x)*3
            buf[i:i+3] = bytes(col)
    if variant == 0:
        ellipse(buf, 160, 124, 48, 58, (224, 172, 146))
        ellipse(buf, 142, 108, 6, 4, (35, 24, 20))
        ellipse(buf, 178, 108, 6, 4, (35, 24, 20))
        rect(buf, 148, 146, 172, 151, (120, 58, 58))
        ellipse(buf, 160, 86, 50, 22, (36, 26, 24))
    else:
        ellipse(buf, 154, 132, 38, 48, (206, 156, 128))
        ellipse(buf, 141, 118, 5, 5, (35, 25, 22))
        ellipse(buf, 169, 118, 5, 5, (35, 25, 22))
        rect(buf, 146, 150, 164, 155, (120, 58, 58))
        ellipse(buf, 150, 92, 44, 26, (70, 54, 38))
    delta = (frame % 3)*3 - 3
    for i in range(len(buf)):
        v = buf[i] + delta + rnd.randint(-2, 2)
        buf[i] = 0 if v < 0 else 255 if v > 255 else v
    return b'P6\n%d %d\n255\n' % (W, H) + bytes(buf)

for v in (0, 1):
    for f in range(3):
        (out / f"v{v}f{f}.ppm").write_bytes(make(v, f))
PY

"$OUT" enroll --out "$TMP/primary.tpl" \
    --image "$TMP/v0f0.ppm" --image "$TMP/v0f1.ppm" --image "$TMP/v0f2.ppm" \
    | tee "$TMP/enroll.log"
grep -q '^ENROLL_OK' "$TMP/enroll.log"
head -c 8 "$TMP/primary.tpl" | grep -q NOVAFACE
[ "$(stat -c %s "$TMP/primary.tpl")" = 416 ]

"$OUT" verify --template "$TMP/primary.tpl" \
    --image "$TMP/v0f0.ppm" --image "$TMP/v0f1.ppm" --image "$TMP/v0f2.ppm" \
    | tee "$TMP/verify.log"
grep -q '^MATCH' "$TMP/verify.log"

if "$OUT" verify --template "$TMP/primary.tpl" \
    --image "$TMP/v1f0.ppm" --image "$TMP/v1f1.ppm" --image "$TMP/v1f2.ppm" \
    >/dev/null 2>&1; then
    echo "different face was accepted" >&2
    exit 1
fi

"$OUT" enroll --out "$TMP/alt.tpl" \
    --image "$TMP/v1f0.ppm" --image "$TMP/v1f1.ppm" --image "$TMP/v1f2.ppm" >/dev/null
"$OUT" verify --template "$TMP/primary.tpl" --alt "$TMP/alt.tpl" \
    --image "$TMP/v1f0.ppm" --image "$TMP/v1f1.ppm" --image "$TMP/v1f2.ppm" \
    | grep -q '^MATCH'

if "$OUT" enroll --out "$TMP/static.tpl" \
    --image "$TMP/v0f0.ppm" --image "$TMP/v0f0.ppm" --image "$TMP/v0f0.ppm" \
    >/dev/null 2>&1; then
    echo "static replay passed liveness" >&2
    exit 1
fi

if "$OUT" verify --template /nonexistent/tpl --image "$TMP/v0f0.ppm" >/dev/null 2>&1; then
    echo "missing template accepted" >&2
    exit 1
fi

cat > "$TMP/capture.sh" <<'SH'
#!/bin/sh
n=0
[ -f "$NOVA_FACEID_COUNTER" ] && n=$(cat "$NOVA_FACEID_COUNTER")
n=$(( (n + 1) % 3 ))
echo "$n" > "$NOVA_FACEID_COUNTER"
cp "$NOVA_FACEID_TEST_DIR/v0f$n.ppm" "$NOVA_FACEID_FRAME"
SH
chmod +x "$TMP/capture.sh"
export NOVA_FACEID_CAPTURE_CMD="$TMP/capture.sh"
export NOVA_FACEID_COUNTER="$TMP/counter"
export NOVA_FACEID_TEST_DIR="$TMP"
"$OUT" status | grep -q '^READY backend=internal'
"$OUT" enroll --out "$TMP/internal.tpl" --samples 3 | grep -q '^ENROLL_OK'
"$OUT" verify --template "$TMP/internal.tpl" --samples 3 | grep -q '^MATCH'
unset NOVA_FACEID_CAPTURE_CMD NOVA_FACEID_COUNTER NOVA_FACEID_TEST_DIR

echo "FACEID_PROVIDER_HOST_OK"
