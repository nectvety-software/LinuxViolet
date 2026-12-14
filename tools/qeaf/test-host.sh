#!/bin/bash
# Host (x86_64) smoke test for the QEAF runtime: builds the same sources as the
# device binary, runs the template headlessly and renders the canvas to PNG.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TEMPLATE=/mnt/d/desktop-webapps/VQEAFEngine/template_qeapp_native
cd "$HERE"

gcc -O2 -Wall -Wextra -Iinclude -I../ui-kit -I../vqg/engine -o qeaf-run-host \
    src/qeaf-run.c src/qeaf_host.c src/qen_loader.c ../ui-kit/nova-ui.c \
    ../ui-kit/nova-status.c -lm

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

