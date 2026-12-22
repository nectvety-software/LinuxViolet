#!/bin/bash
# Host (x86_64) smoke test for the QEAF runtime: builds the same sources as the
# device binary, runs the template headlessly and renders the canvas to PNG.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TEMPLATE=/mnt/d/desktop-webapps/VQEAFEngine/template_qeapp_native
cd "$HERE"

gcc -O2 -Wall -Wextra -Iinclude -I../ui-kit -I../vqg/engine -o qeaf-run-host \
    src/qeaf-run.c src/qeaf_host.c src/qen_loader.c ../ui-kit/nova-ui.c ../ui-kit/nova-volume.c \
    ../ui-kit/nova-gesture.c ../ui-kit/nova-home-indicator.c \
    ../ui-kit/nova-status.c ../ui-kit/nova-clipboard.c \
    ../ui-kit/nova-kb.c -lm

rm -rf test/app-host
mkdir -p test/app-host/native/x86_64 test/app-host/assets
cp "$TEMPLATE/assets/icon.rgba" test/app-host/assets/icon.rgba
python3 make-qen.py "$TEMPLATE/src" test/app-host/native/x86_64/app.qen --arch x86_64
python3 - <<'EOF'
import json
m = {"format": "qeapp", "format_version": 2, "abi_version": 6,
     "runtime": "native", "id": "org.novalinux.hello", "name": "Hello QEAF",
     "version": "1.0.0", "entry": "native/x86_64/app.qen",
     "icon": "assets/icon.rgba", "architecture": ["x86_64"],
     "permissions": ["ui.display", "input.receive"]}
open("test/app-host/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF

QEAF_HEADLESS=1 QEAF_SNAPSHOT=test/host.ppm ./qeaf-run-host test/app-host
python3 ppm2png.py test/host.ppm test/host.png

# package extraction paths: .qeapp, .vqea container and self-extracting bundle
python3 - <<'EOF'
from pathlib import Path
import sys
sys.path.insert(0, ".")
sys.argv = ["x"]
from make_test_packages import zip_tree, build_vqea, build_vqea_decorated
test = Path("test")
zip_tree(test / "app-host", test / "hello-host.qeapp")
# Signed with the SDK writer, so `vqea.py validate` accepts it too.
build_vqea(test / "hello-host.qeapp", test / "hello-host.vqea")
# The decorated bundle puts asset_library/fonts before package in sorted JSON;
# direct qeaf-run must still use package.size/package.sha256.
build_vqea_decorated(test / "hello-host.qeapp", test / "hello-host-decorated.vqea")
EOF
python3 qeaf-bundle.py --runtime qeaf-run-host --app test/app-host -o test/hello-host.vqea-run

python3 - <<'EOF'
import json
import sys
from pathlib import Path
sys.path.insert(0, ".")
from make_test_packages import load_vqea, TEST

vqea = load_vqea()
source = TEST / "hello-host-decorated.vqea"
entries = vqea.read_bundle(source)
manifest = json.loads(entries["manifest.vqea.json"])
payload_path = manifest["entry"]
payload = entries[payload_path]
package = dict(manifest["package"])


def write(name, mutate):
    copy = dict(entries)
    doc = json.loads(entries["manifest.vqea.json"])
    mutate(doc)
    copy["manifest.vqea.json"] = (
        json.dumps(doc, indent=2, sort_keys=True) + "\n").encode("utf-8")
    copy["SIGNATURE"] = vqea.sign_entries(copy).encode("ascii")
    vqea.write_bundle(copy, TEST / name)


def bad_size(doc):
    doc["package"]["size"] += 1


def bad_sha(doc):
    doc["package"]["sha256"] = "0" * 64


def bad_path(doc):
    doc["package"]["path"] = "payload/other.qeapp"


def legacy(doc):
    del doc["package"]
    doc["size"] = len(payload)
    doc["sha256"] = package["sha256"]


for name, mutate in (("bad-size.vqea", bad_size), ("bad-sha.vqea", bad_sha),
                     ("bad-path.vqea", bad_path), ("legacy.vqea", legacy)):
    write(name, mutate)
EOF

for pkg in test/hello-host.qeapp test/hello-host.vqea test/hello-host-decorated.vqea test/legacy.vqea test/hello-host.vqea-run; do
    echo "== $pkg"
    QEAF_HEADLESS=1 ./qeaf-run-host "$pkg" 2>&1 | grep -E "qeaf-run: (dir|abi|start|exit)|load failed|cannot"
done

for pkg in test/bad-size.vqea test/bad-sha.vqea test/bad-path.vqea; do
    echo "== reject $pkg"
    if QEAF_HEADLESS=1 ./qeaf-run-host "$pkg" >/tmp/qeaf-bad.log 2>&1; then
        echo "ERROR: $pkg was accepted"
        cat /tmp/qeaf-bad.log
        exit 1
    fi
    grep -E "qeaf-run: \.vqea rejected" /tmp/qeaf-bad.log
done

# ABI v7: real on_tick ticks and app-private storage. The source lives in the
# SDK's acceptance sample; make-qen compiles it against the OS include tree.
echo "== ABI v7 timer/storage"
V7SRC=/mnt/d/desktop-webapps/VQEAFEngine/examples/abi7-timer-storage-qeapp-native/src
rm -rf test/abi7
mkdir -p test/abi7/native/x86_64
python3 make-qen.py "$V7SRC" test/abi7/native/x86_64/app.qen --abi 7 --arch x86_64
python3 - <<'EOF'
import json
m = {"format": "qeapp", "format_version": 2, "abi_version": 7,
     "runtime": "native", "id": "org.novalinux.abi7", "name": "ABI v7 probe",
     "version": "1.0.0", "entry": "native/x86_64/app.qen",
     "icon": "assets/icon.rgba", "architecture": ["x86_64"],
     "permissions": ["ui.display", "input.receive", "storage.read",
                     "storage.write.app"]}
open("test/abi7/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF
rm -rf /tmp/qeaf-abi7-test
QEAF_HEADLESS=1 QEAF_TEST_TICKS=5 QEAF_TICK_MS=16 \
QEAF_APP_DATA=/tmp/qeaf-abi7-test \
    ./qeaf-run-host test/abi7 >test/abi7.log 2>&1
grep -q "V7-READ v7-tick" test/abi7.log
grep -q "V7-TRAVERSAL=-1" test/abi7.log
grep -q "V7-TICK 5 dt=16" test/abi7.log
test "$(cat /tmp/qeaf-abi7-test/tick.txt)" = "v7-tick"
echo "ABI7_OK"

# Same v7 module without storage permissions: write/list/remove must be denied.
python3 - <<'EOF'
import json
path = "test/abi7/manifest.json"
m = json.load(open(path))
m["permissions"] = ["ui.display", "input.receive"]
open(path, "w").write(json.dumps(m, indent=2) + "\n")
EOF
rm -rf /tmp/qeaf-abi7-deny
QEAF_HEADLESS=1 QEAF_TEST_TICKS=1 QEAF_APP_DATA=/tmp/qeaf-abi7-deny \
    ./qeaf-run-host test/abi7 >test/abi7-deny.log 2>&1
grep -q "V7-WRITE=-1" test/abi7-deny.log
grep -q "V7-LIST=-1" test/abi7-deny.log
echo "ABI7_PERMISSION_OK"

# ABI v8: shared OS clipboard, headless IME contract and font scale.
echo "== ABI v8 OS services"
V8SRC=/mnt/d/desktop-webapps/VQEAFEngine/examples/abi8-os-services-qeapp-native
rm -rf test/abi8 test/abi8-state
mkdir -p test/abi8/native/x86_64
# The upstream sample manifest ships the arm64 entry/architecture; patch the
# copy for this x86_64 host test while keeping abi_version 8 and permissions.
python3 - <<'EOF'
import json
src = "/mnt/d/desktop-webapps/VQEAFEngine/examples/abi8-os-services-qeapp-native/manifest.json"
m = json.load(open(src))
m["entry"] = "native/x86_64/app.qen"
m["architecture"] = ["x86_64"]
open("test/abi8/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF
python3 make-qen.py "$V8SRC/src" test/abi8/native/x86_64/app.qen --abi 8 --arch x86_64
NOVA_STATE_DIR="$PWD/test/abi8-state" QEAF_HEADLESS=1 \
    ./qeaf-run-host test/abi8 >test/abi8.log 2>&1
grep -q "V8-CREATE abi=8" test/abi8.log
grep -q "V8-CLIP-EMPTY 0" test/abi8.log
grep -q "V8-CLIP-TEXT1 0" test/abi8.log
grep -q "V8-CLIP-DEDUP 0" test/abi8.log
grep -q "V8-CLIP-COUNT 2" test/abi8.log
grep -q "V8-CLIP-COUNT3 3" test/abi8.log
grep -q "V8-CLIP-PEEK-TEXT 1 first entry" test/abi8.log
grep -q "V8-CLIP-PEEK-URI 4 https://example.com/page" test/abi8.log
grep -q "V8-CLIP-BADFILE -1" test/abi8.log
grep -q "V8-IME-HEADLESS -1" test/abi8.log
grep -q "V8-STOP 1" test/abi8.log
echo "ABI8_OK"

# ABI v9: host-brokered internet connectivity. A loopback echo server on
# 127.0.0.1:47819 answers "ping" with "pong:ping"; a second listener on
# 127.0.0.1:47818 accepts nothing so the socket-limit check can open eight
# sockets; 127.0.0.1:47817 is closed and must report QEAF_NET_ERR_REFUSED.
echo "== ABI v9 internet connectivity"
V9SRC=/mnt/d/desktop-webapps/VQEAFEngine/examples/abi9-internet-qeapp-native
rm -rf test/abi9 test/abi9-deny
mkdir -p test/abi9/native/x86_64 test/abi9-deny/native/x86_64
# The upstream sample manifest ships the arm64 entry/architecture; patch the
# copy for this x86_64 host test while keeping abi_version 9 and permissions.
python3 - <<'EOF'
import json
src = "/mnt/d/desktop-webapps/VQEAFEngine/examples/abi9-internet-qeapp-native/manifest.json"
m = json.load(open(src))
m["entry"] = "native/x86_64/app.qen"
m["architecture"] = ["x86_64"]
open("test/abi9/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF
python3 make-qen.py "$V9SRC/src" test/abi9/native/x86_64/app.qen --abi 9 --arch x86_64
python3 - <<'EOF' &
import socket
echo = socket.socket()
echo.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
echo.bind(("127.0.0.1", 47819))
echo.listen(1)
hold = socket.socket()
hold.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
hold.bind(("127.0.0.1", 47818))
hold.listen(16)
conn, _ = echo.accept()
data = conn.recv(64)
conn.sendall(b"pong:" + data)
conn.close()
echo.close()
hold.close()
EOF
ECHO_PID=$!
sleep 0.3
QEAF_HEADLESS=1 ./qeaf-run-host test/abi9 >test/abi9.log 2>&1
wait "$ECHO_PID" || true
grep -q "V9-CREATE abi=9" test/abi9.log
grep -q "V9-RESOLVE 9 127.0.0.1" test/abi9.log
grep -q "V9-RESOLVE-LOCALHOST 9 127.0.0.1" test/abi9.log
grep -q "V9-RESOLVE-EMPTY -3" test/abi9.log
grep -q "V9-RESOLVE-SMALL -3" test/abi9.log
grep -q "V9-OPEN-BADPORT -3" test/abi9.log
grep -q "V9-OPEN-BADKIND -3" test/abi9.log
grep -q "V9-BAD-STATE -3" test/abi9.log
grep -q "V9-BAD-CLOSE -3" test/abi9.log
grep -q "V9-CONNECT-REFUSED -7" test/abi9.log
grep -q "V9-CLOSE-REFUSED 0" test/abi9.log
grep -q "V9-SEND 4" test/abi9.log
grep -q "V9-ECHO 9 pong:ping" test/abi9.log
grep -q "V9-CLOSE 0" test/abi9.log
grep -q "V9-LIMIT-OPENED 8" test/abi9.log
grep -q "V9-LIMIT -4" test/abi9.log
grep -q "V9-STOP 1" test/abi9.log
echo "ABI9_OK"

# Same v9 module without net.internet: every network call is denied (-2).
cp test/abi9/manifest.json test/abi9-deny/manifest.json
python3 - <<'EOF'
import json
path = "test/abi9-deny/manifest.json"
m = json.load(open(path))
m["permissions"] = ["ui.display"]
open(path, "w").write(json.dumps(m, indent=2) + "\n")
EOF
cp test/abi9/native/x86_64/app.qen test/abi9-deny/native/x86_64/app.qen
QEAF_HEADLESS=1 ./qeaf-run-host test/abi9-deny >test/abi9-deny.log 2>&1
grep -q "V9-RESOLVE -2" test/abi9-deny.log
grep -q "V9-OPEN -2" test/abi9-deny.log
grep -q "V9-STOP 1" test/abi9-deny.log
echo "ABI9_PERMISSION_OK"

# ABI v10: OS-owned system overlay. The probe shows three pills, hits the
# queue limit, updates progress, polls actions and hides one; the headless
# snapshot includes the OS-drawn pills because qeaf_host_snapshot() composes
# them into the canvas.
echo "== ABI v10 system overlay"
V10SRC=/mnt/d/desktop-webapps/VQEAFEngine/examples/abi10-overlay-qeapp-native
rm -rf test/abi10 test/abi10-deny
mkdir -p test/abi10/native/x86_64 test/abi10-deny/native/x86_64
python3 - <<'EOF'
import json
src = "/mnt/d/desktop-webapps/VQEAFEngine/examples/abi10-overlay-qeapp-native/manifest.json"
m = json.load(open(src))
m["entry"] = "native/x86_64/app.qen"
m["architecture"] = ["x86_64"]
open("test/abi10/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF
python3 make-qen.py "$V10SRC/src" test/abi10/native/x86_64/app.qen --abi 10 --arch x86_64
QEAF_HEADLESS=1 QEAF_SNAPSHOT=test/abi10.ppm \
    ./qeaf-run-host test/abi10 >test/abi10.log 2>&1
grep -q "V10-CREATE abi=10" test/abi10.log
grep -q "V10-SHOW1 0" test/abi10.log
grep -q "V10-SHOW2 0" test/abi10.log
grep -q "V10-SHOW3 0" test/abi10.log
grep -q "V10-LIMIT -4" test/abi10.log
grep -q "V10-UPDATE 0" test/abi10.log
grep -q "V10-BADUPDATE -5" test/abi10.log
grep -q "V10-POLL 0" test/abi10.log
grep -q "V10-POLLBITS 0" test/abi10.log
grep -q "V10-HIDE2 0" test/abi10.log
grep -q "V10-BADHIDE -5" test/abi10.log
grep -q "V10-STOP 1" test/abi10.log
test -s test/abi10.ppm
echo "ABI10_OK"

# Same v10 module without ui.overlay: every overlay call is denied (-2).
cp test/abi10/manifest.json test/abi10-deny/manifest.json
python3 - <<'EOF'
import json
path = "test/abi10-deny/manifest.json"
m = json.load(open(path))
m["permissions"] = ["ui.display"]
open(path, "w").write(json.dumps(m, indent=2) + "\n")
EOF
cp test/abi10/native/x86_64/app.qen test/abi10-deny/native/x86_64/app.qen
QEAF_HEADLESS=1 ./qeaf-run-host test/abi10-deny >test/abi10-deny.log 2>&1
grep -q "V10-CREATE abi=10" test/abi10-deny.log
grep -q "V10-SHOW1 -2" test/abi10-deny.log
grep -q "V10-STOP 1" test/abi10-deny.log
echo "ABI10_PERMISSION_OK"

# ABI v11: OS-brokered PCM audio service (nova-audiod mock backend). The
# probe opens playback/capture, writes/reads S16_LE frames, sets media volume
# and route, and reads status; the daemon uses the real audio_service crate.
echo "== ABI v11 audio service"
V11SRC=/mnt/d/desktop-webapps/VQEAFEngine/examples/abi11-audio-qeapp-native
ABI11_SOCK=/tmp/qeaf-abi11-audio.sock
ABI11_STATE=/tmp/qeaf-abi11-audio-state
rm -rf test/abi11 test/abi11-deny "$ABI11_STATE" "$ABI11_SOCK"
mkdir -p test/abi11/native/x86_64 test/abi11-deny/native/x86_64 "$ABI11_STATE"
python3 - <<'EOF'
import json
src = "/mnt/d/desktop-webapps/VQEAFEngine/examples/abi11-audio-qeapp-native/manifest.json"
m = json.load(open(src))
m["entry"] = "native/x86_64/app.qen"
m["architecture"] = ["x86_64"]
open("test/abi11/manifest.json", "w").write(json.dumps(m, indent=2) + "\n")
EOF
python3 make-qen.py "$V11SRC/src" test/abi11/native/x86_64/app.qen --abi 11 --arch x86_64
NATIVE_DIR=$(cd "$HERE/../../native" && pwd)
CARGO_BIN=/root/.cargo/bin/cargo
[ -x "$CARGO_BIN" ] || CARGO_BIN=$(command -v cargo)
( cd "$NATIVE_DIR" && "$CARGO_BIN" build --quiet --target x86_64-unknown-linux-gnu --bin nova-audiod )
cp "$NATIVE_DIR/target/x86_64-unknown-linux-gnu/debug/nova-audiod" test/nova-audiod-host
./test/nova-audiod-host --mock --socket "$ABI11_SOCK" \
    --state-dir "$ABI11_STATE" >test/abi11-audiod.log 2>&1 &
AUDIOD_PID=$!
sleep 0.3
set +e
NOVA_AUDIO_SOCKET="$ABI11_SOCK" QEAF_HEADLESS=1 \
    ./qeaf-run-host test/abi11 >test/abi11.log 2>&1
ABI11_RC=$?
set -e
kill "$AUDIOD_PID" 2>/dev/null || true
wait "$AUDIOD_PID" 2>/dev/null || true
rm -f "$ABI11_SOCK"
if [ "$ABI11_RC" -ne 0 ]; then
    cat test/abi11.log
    cat test/abi11-audiod.log
    exit 1
fi
grep -q "V11-CREATE abi=11" test/abi11.log
grep -q "V11-SERVICE 1" test/abi11.log
grep -q "V11-OPEN-BADRATE -3" test/abi11.log
grep -q "V11-OPEN-BADDIR -3" test/abi11.log
grep -q "V11-CLOSE-BAD -6" test/abi11.log
grep -q "V11-OPEN 1" test/abi11.log
grep -q "V11-BUSY -9" test/abi11.log
grep -q "V11-WRITE 1920" test/abi11.log
grep -q "V11-WRITE-ARG -3" test/abi11.log
grep -q "V11-CLOSE 0" test/abi11.log
grep -q "V11-CLOSE-TWICE -6" test/abi11.log
grep -q "V11-CAP-OPEN 1" test/abi11.log
grep -q "V11-READ 320" test/abi11.log
grep -q "V11-CAP-CLOSE 0" test/abi11.log
grep -q "V11-VOL-SET 0" test/abi11.log
grep -q "V11-VOL-GET 60" test/abi11.log
grep -q "V11-VOL-BAD -3" test/abi11.log
grep -q "V11-ROUTE 0" test/abi11.log
grep -q "V11-ROUTE-BAD -3" test/abi11.log
grep -q "V11-STATUS-LEN-POS 1" test/abi11.log
grep -q "V11-STATUS mock=1 card=0 playback=0 capture=0 route=speaker volume=60 muted=0" test/abi11.log
grep -q "V11-STOP 1" test/abi11.log
echo "ABI11_OK"

# Same v11 module without audio.playback/audio.capture: every audio call is
# denied with QEAF_AUDIO_ERR_PERM (-2).
cp test/abi11/manifest.json test/abi11-deny/manifest.json
python3 - <<'EOF'
import json
path = "test/abi11-deny/manifest.json"
m = json.load(open(path))
m["permissions"] = ["ui.display"]
open(path, "w").write(json.dumps(m, indent=2) + "\n")
EOF
cp test/abi11/native/x86_64/app.qen test/abi11-deny/native/x86_64/app.qen
QEAF_HEADLESS=1 ./qeaf-run-host test/abi11-deny >test/abi11-deny.log 2>&1
grep -q "V11-CREATE abi=11" test/abi11-deny.log
grep -q "V11-SERVICE 1" test/abi11-deny.log
grep -q "V11-OPEN -2" test/abi11-deny.log
grep -q "V11-CAP-OPEN -2" test/abi11-deny.log
grep -q "V11-VOL-SET -2" test/abi11-deny.log
grep -q "V11-VOL-GET -2" test/abi11-deny.log
grep -q "V11-ROUTE -2" test/abi11-deny.log
grep -q "V11-STATUS-LEN-POS 0" test/abi11-deny.log
grep -q "V11-DENY-CLOSE -2" test/abi11-deny.log
grep -q "V11-STOP 1" test/abi11-deny.log
echo "ABI11_PERMISSION_OK"

