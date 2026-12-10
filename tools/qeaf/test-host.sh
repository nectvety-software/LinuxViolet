#!/bin/bash
# Host (x86_64) smoke test for the QEAF runtime: builds the same sources as the
# device binary, runs the template headlessly and renders the canvas to PNG.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TEMPLATE=/mnt/d/desktop-webapps/VQEAFEngine/template_qeapp_native
cd "$HERE"

gcc -O2 -Wall -Wextra -Iinclude -I../ui-kit -o qeaf-run-host \
    src/qeaf-run.c src/qeaf_host.c src/qen_loader.c ../ui-kit/nova-ui.c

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
import shutil, sys, zipfile
from pathlib import Path
sys.path.insert(0, ".")
sys.argv = ["x"]
from make_test_packages import zip_tree, write_json, CONTAINER
test = Path("test")
zip_tree(test / "app-host", test / "hello-host.qeapp")
stage = test / "container-host"
if stage.exists():
    shutil.rmtree(stage)
(stage / "payload").mkdir(parents=True)
manifest = CONTAINER.copy()
manifest["entry"] = "payload/hello-host.qeapp"
manifest["package"] = {"path": "payload/hello-host.qeapp"}
write_json(stage / "manifest.vqea.json", manifest)
shutil.copy2(test / "hello-host.qeapp", stage / "payload" / "hello-host.qeapp")
(stage / "SIGNATURE").write_text("0" * 64 + "\n")
zip_tree(stage, test / "hello-host.vqea")
EOF
python3 qeaf-bundle.py --runtime qeaf-run-host --app test/app-host -o test/hello-host.vqea-run

for pkg in test/hello-host.qeapp test/hello-host.vqea test/hello-host.vqea-run; do
    echo "== $pkg"
    QEAF_HEADLESS=1 ./qeaf-run-host "$pkg" 2>&1 | grep -E "qeaf-run: (dir|abi|start|exit)|load failed|cannot"
done

