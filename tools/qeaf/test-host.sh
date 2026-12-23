#!/bin/bash
# Host (x86_64) smoke test for the QEAF runtime: builds the same sources as the
# device binary, runs the template headlessly and renders the canvas to PNG.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TEMPLATE=/mnt/d/desktop-webapps/VQEAFEngine/template_qeapp_native
cd "$HERE"

gcc -O2 -Wall -Wextra -Iinclude -I../ui-kit -I../vqg/engine -o qeaf-run-host \
    src/qeaf-run.c src/qeaf_host.c src/qen_loader.c src/pkg_container.c \
    src/pkg_caps.c src/pkg_select.c src/qeaf_crypto.c src/qeaf_gpu_ipc.c \
    ../ui-kit/nova-ui.c ../ui-kit/nova-volume.c \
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
     "version": "1.0.0", "min_os": "0.3.0", "entry": "native/x86_64/app.qen",
     "icon": "assets/icon.rgba", "architecture": ["x86_64"],
     "permissions": ["ui.display", "input.receive"], "dependencies": []}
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

# VQEAF Container Format v1.0: the same package written with the shared 64-byte
# header/trailer must load through the same loader, render an identical frame,
# verify on its own, and be rejected once a payload byte is flipped. Skipped when
# the SDK or python3 is unavailable.
SDK_CLI=/mnt/d/desktop-webapps/VQEAFEngine/sdk/cli/qeaf.py
if command -v python3 >/dev/null 2>&1 && [ -f "$SDK_CLI" ]; then
    echo "== vqeaf/1.0 container"
    python3 "$SDK_CLI" container test/hello-host.qeapp --output test/hello-host-v1.qeapp
    gcc -O2 -Wall -Wextra -Iinclude -Isrc -o qeaf-verify-host \
        src/qeaf-verify.c src/qeaf_crypto.c src/pkg_container.c
    ./qeaf-verify-host test/hello-host-v1.qeapp | \
        grep -E "VERIFY (type|trust|entries|archive_sha256)|^OK$"
    # The legacy path must keep working next to the new one: the signed .vqea
    # bundle still verifies through its own ZIP/HMAC route.
    ./qeaf-verify-host test/hello-host.vqea | grep -E "VERIFY type=VQEA|^OK$"
    echo "VERIFY_LEGACY_OK"
    QEAF_HEADLESS=1 QEAF_SNAPSHOT=test/host-v1.ppm ./qeaf-run-host test/hello-host-v1.qeapp \
        2>&1 | grep -E "qeaf-run: (dir|abi|start|exit)"
    cmp test/host.ppm test/host-v1.ppm
    echo "CONTAINER_RENDER_MATCH"
    python3 - <<'EOF'
from pathlib import Path
data = bytearray(Path("test/hello-host-v1.qeapp").read_bytes())
data[-200] ^= 0xFF          # inside the payload: CRC and archive digest must catch it
Path("test/bad-container.qeapp").write_bytes(bytes(data))
EOF
    if QEAF_HEADLESS=1 ./qeaf-run-host test/bad-container.qeapp >/tmp/qeaf-container-bad.log 2>&1; then
        echo "ERROR: tampered container was accepted"
        cat /tmp/qeaf-container-bad.log
        exit 1
    fi
    grep -E "container rejected" /tmp/qeaf-container-bad.log
    if ./qeaf-verify-host test/bad-container.qeapp >/tmp/qeaf-container-verify.log 2>&1; then
        echo "ERROR: tampered container verified"
        exit 1
    fi
    grep -E "^ERROR" /tmp/qeaf-container-verify.log
    echo "CONTAINER_OK"
fi

# Phase 6: Ed25519 over archive_sha256 and the delta patch. The fixtures come
# from the SDK repo's format tests (same bytes the Rust reader checks); the
# device verifier must accept the good ones and refuse every damaged variant.
P6_FIXTURES=${QEAF_P6_FIXTURES:-/mnt/d/desktop-webapps/VQEAFEngine/crates/qeaf-format/tests/fixtures}
if [ -f "$P6_FIXTURES/container_signed.qeapp" ] && [ -x ./qeaf-verify-host ]; then
    echo "== signature and delta (Phase 6)"
    cp "$P6_FIXTURES/container_signed.qeapp" test/p6-signed.qeapp
    cp "$P6_FIXTURES/container_delta.vqea" test/p6-delta.vqea
    cp "$P6_FIXTURES/container_delta_base.vqea" test/p6-base.vqea
    cp "$P6_FIXTURES/container_delta_target.vqea" test/p6-target.vqea

    ./qeaf-verify-host test/p6-signed.qeapp >test/p6-signed.log
    grep -q "VERIFY signed=ed25519" test/p6-signed.log
    grep -q "VERIFY signature_fingerprint=56475aa75463474c0285df5dbf2bcab73da651358839e9b77481b2eab107708c" \
        test/p6-signed.log
    grep -q "^OK$" test/p6-signed.log
    echo "SIGNED_VERIFY_OK"

    # A flipped signature byte is refused even after the CRCs are repaired, so
    # the refusal is Ed25519's and not a CRC accident.
    python3 - <<'EOF'
import json, struct, zlib
from pathlib import Path

data = bytearray(Path("test/p6-signed.qeapp").read_bytes())
payload_off = struct.unpack_from("<Q", data, 32)[0]
payload_len = struct.unpack_from("<Q", data, 40)[0]
manifest_len = struct.unpack_from("<I", data, 24)[0]
manifest = json.loads(bytes(data[64:64 + manifest_len]))
slot = next(e["offset"] for e in manifest["entries"]
            if e["path"] == "signature/ed25519.sig")
data[slot + 5] ^= 0x40
# repair payload and trailer CRCs so only the signature itself is wrong
crc = zlib.crc32(bytes(data[payload_off:payload_off + payload_len])) & 0xFFFFFFFF
struct.pack_into("<I", data, len(data) - 64 + 8, crc)
struct.pack_into("<I", data, len(data) - 64 + 48, 0)
t_crc = zlib.crc32(bytes(data[-64:])) & 0xFFFFFFFF
struct.pack_into("<I", data, len(data) - 64 + 48, t_crc)
Path("test/p6-bad-signature.qeapp").write_bytes(bytes(data))
EOF
    if ./qeaf-verify-host test/p6-bad-signature.qeapp >test/p6-bad-signature.log 2>&1; then
        echo "ERROR: a bad signature was accepted"
        cat test/p6-bad-signature.log
        exit 1
    fi
    grep -q "Ed25519 signature" test/p6-bad-signature.log
    echo "SIGNED_REJECT_OK"

    ./qeaf-verify-host test/p6-delta.vqea --apply-delta test/p6-base.vqea \
        -o test/p6-rebuilt.vqea >test/p6-delta.log
    grep -q "DELTA_OK" test/p6-delta.log
    cmp test/p6-rebuilt.vqea test/p6-target.vqea
    echo "DELTA_APPLY_OK"

    if ./qeaf-verify-host test/p6-delta.vqea --apply-delta test/p6-target.vqea \
        >test/p6-delta-badbase.log 2>&1; then
        echo "ERROR: a patch applied to the wrong base"
        exit 1
    fi
    grep -q "base_sha256" test/p6-delta-badbase.log
    echo "DELTA_WRONG_BASE_OK"

    python3 - <<'EOF'
from pathlib import Path
import struct, zlib
data = bytearray(Path("test/p6-delta.vqea").read_bytes())
payload_off = struct.unpack_from("<Q", data, 32)[0]
payload_len = struct.unpack_from("<Q", data, 40)[0]
# The patch entry is the only payload entry here: flip a byte inside it.
data[payload_off + 40] ^= 0xFF
crc = zlib.crc32(bytes(data[payload_off:payload_off + payload_len])) & 0xFFFFFFFF
struct.pack_into("<I", data, len(data) - 64 + 8, crc)
struct.pack_into("<I", data, len(data) - 64 + 48, 0)
t_crc = zlib.crc32(bytes(data[-64:])) & 0xFFFFFFFF
struct.pack_into("<I", data, len(data) - 64 + 48, t_crc)
Path("test/p6-delta-broken.vqea").write_bytes(bytes(data))
EOF
    if ./qeaf-verify-host test/p6-delta-broken.vqea --apply-delta test/p6-base.vqea \
        >test/p6-delta-broken.log 2>&1; then
        echo "ERROR: a corrupt patch was applied"
        exit 1
    fi
    grep -E "^ERROR" test/p6-delta-broken.log
    echo "DELTA_CORRUPT_OK"

    # A delta container is not runnable on its own.
    if QEAF_HEADLESS=1 ./qeaf-run-host test/p6-delta.vqea >test/p6-delta-run.log 2>&1; then
        echo "ERROR: a delta container was run"
        exit 1
    fi
    grep -q "delta container" test/p6-delta-run.log
    echo "DELTA_NOT_RUNNABLE_OK"
fi

# Variant selection (Phase 4): one package, three payloads, chosen from
# target.cpu/gpu/memory. QEAF_TEST_* forces a capability set on the host.
echo "== variant selection (unit)"
gcc -O2 -Wall -Wextra -Iinclude -Isrc -o test-pkg-select \
    test/test-pkg-select.c src/pkg_select.c
./test-pkg-select

echo "== variant selection (multi-variant package)"
python3 - <<'EOF'
import sys
from pathlib import Path
sys.path.insert(0, "/mnt/d/desktop-webapps/VQEAFEngine")
from sdk.qeapp import container

app = Path("test/app-host")
module = (app / "native/x86_64/app.qen").read_bytes()
entries = {
    "manifest.json": (app / "manifest.json").read_bytes(),
    "native/x86_64/app.qen": module,
    "native/x86_64/app_gpu.qen": module,
    "assets/icon.rgba": (app / "assets/icon.rgba").read_bytes(),
}
manifest = container.build_manifest(
    kind="app", app_id="org.novalinux.multi", name="Multi variant",
    version="1.0.0", min_runtime="0.3.0", entry="native/x86_64/app.qen",
    target=container.target_block(arch="x86_64", simd=["sse2"],
                                  gpu_backends=["vulkan"], min_ram_kb=65536),
    variants=[
        container.variant(kind="native", variant_id="native-gpu", arch="x86_64",
                          path="native/x86_64/app_gpu.qen", priority=100,
                          gpu=["vulkan"], simd=["sse2"]),
        container.variant(kind="native", variant_id="native-generic", arch="x86_64",
                          path="native/x86_64/app.qen", priority=50),
        container.variant(kind="vqe", variant_id="bytecode",
                          path="module/app.vqe", priority=10),
    ])
Path("test/multi-variant-v1.qeapp").write_bytes(
    container.build_container("app", manifest, entries))
gpu_only = container.build_manifest(
    kind="app", app_id="org.novalinux.gpuonly", name="GPU only",
    version="1.0.0", min_runtime="0.3.0", entry="native/x86_64/app_gpu.qen",
    target=container.target_block(arch="x86_64", simd=["sse2"],
                                  gpu_backends=["vulkan"], min_ram_kb=65536),
    variants=[container.variant(kind="native", variant_id="native-gpu",
                                arch="x86_64", path="native/x86_64/app_gpu.qen",
                                priority=100, gpu=["vulkan"], simd=["sse2"])],
    extra={"render": ["gpu"]})
Path("test/gpu-only-v1.qeapp").write_bytes(
    container.build_container("app", gpu_only, entries))
print("wrote multi-variant + gpu-only packages")
EOF

pick() {
    QEAF_HEADLESS=1 "$@" ./qeaf-run-host test/multi-variant-v1.qeapp 2>&1 | \
        grep -E "qeaf-run: (variant=|SAI_|THIEU_|E_)|start\(\)"
}

echo "-- GPU present"
pick env QEAF_TEST_GPU=vulkan | grep -q "variant=native-gpu path=native/x86_64/app_gpu.qen render=gpu"
pick env QEAF_TEST_GPU=vulkan | grep -q "start() = 0"
echo "VARIANT_GPU_OK"

echo "-- GPU absent (software renderer, generic module)"
pick env QEAF_TEST_GPU=none | grep -q "variant=native-generic path=native/x86_64/app.qen render=cpu"
pick env QEAF_TEST_GPU=none | grep -q "start() = 0"
echo "VARIANT_SOFTWARE_FALLBACK_OK"

echo "-- low RAM"
if QEAF_HEADLESS=1 QEAF_TEST_RAM_KB=1024 ./qeaf-run-host test/multi-variant-v1.qeapp \
        >/tmp/qeaf-ram.log 2>&1; then
    echo "ERROR: package ran with 1 MiB of RAM"; cat /tmp/qeaf-ram.log; exit 1
fi
grep -q "THIEU_RAM" /tmp/qeaf-ram.log
echo "VARIANT_THIEU_RAM_OK"

echo "-- wrong CPU"
if QEAF_HEADLESS=1 QEAF_TEST_ARCH=aarch64 ./qeaf-run-host test/multi-variant-v1.qeapp \
        >/tmp/qeaf-arch.log 2>&1; then
    echo "ERROR: arm64 package ran on a mismatched capability set"; cat /tmp/qeaf-arch.log; exit 1
fi
grep -q "SAI_ARCH" /tmp/qeaf-arch.log
echo "VARIANT_SAI_ARCH_OK"

echo "-- GPU-only package without a GPU backend"
if QEAF_HEADLESS=1 QEAF_TEST_GPU=none ./qeaf-run-host test/gpu-only-v1.qeapp \
        >/tmp/qeaf-gpu.log 2>&1; then
    echo "ERROR: GPU-only package ran without a GPU"; cat /tmp/qeaf-gpu.log; exit 1
fi
grep -q "SAI_GPU_FORMAT" /tmp/qeaf-gpu.log
echo "VARIANT_SAI_GPU_FORMAT_OK"

# Phase 5: profile assets, install-time filtering and streamed reads.
echo "== profiles and streaming"
gcc -O2 -Wall -Wextra -Iinclude -Isrc -o qeaf-extract-host \
    src/qeaf-extract.c src/qeaf_crypto.c src/pkg_container.c
gcc -O2 -Wall -Wextra -Iinclude -Isrc -o test-container-stream \
    test/test-container-stream.c src/pkg_container.c src/qeaf_crypto.c

PROJ=/tmp/qeaf-profile-proj
rm -rf "$PROJ" && cp -a /mnt/d/desktop-webapps/VQEAFEngine/examples/abi8-os-services-qeapp-native "$PROJ"
mkdir -p "$PROJ/advanced/hdpi" "$PROJ/advanced/xhdpi" "$PROJ/advanced/common"
python3 - <<'EOF'
from pathlib import Path
Path("/tmp/qeaf-profile-proj/advanced/hdpi/splash.bin").write_bytes(bytes(range(256)) * 900)
Path("/tmp/qeaf-profile-proj/advanced/xhdpi/splash.bin").write_bytes(bytes(range(256)) * 1600)
Path("/tmp/qeaf-profile-proj/advanced/common/strings.txt").write_text("hello\n")
EOF
python3 /mnt/d/desktop-webapps/VQEAFEngine/sdk/cli/vqea.py build "$PROJ" \
    --no-build --no-library --container v1 --output test/profile-all.vqea >/dev/null
python3 /mnt/d/desktop-webapps/VQEAFEngine/sdk/cli/vqea.py build "$PROJ" \
    --no-build --no-library --container v1 --profiles hdpi \
    --output test/profile-hdpi.vqea | grep -E "profiles hdpi"
ALL=$(wc -c < test/profile-all.vqea)
HD=$(wc -c < test/profile-hdpi.vqea)
echo "size all=$ALL hdpi=$HD"
test "$HD" -lt "$ALL"
./qeaf-extract-host --list test/profile-all.vqea
./qeaf-extract-host test/profile-all.vqea /tmp/qeaf-prof-out --profiles hdpi | \
    grep -q "skipped=[1-9]"
test ! -e /tmp/qeaf-prof-out/advanced/xhdpi/splash.bin
test -e /tmp/qeaf-prof-out/advanced/hdpi/splash.bin
echo "PROFILE_FILTER_OK"

# A streamed entry is served in chunks, never loaded whole.
HASH=$(./test-container-stream test/profile-all.vqea advanced/hdpi/splash.bin | \
    sed -n 's/.*sha256=//p')
test -n "$HASH"
python3 - "$HASH" <<'EOF'
import sys
from pathlib import Path
sys.path.insert(0, "/mnt/d/desktop-webapps/VQEAFEngine")
from sdk.qeapp import container
info = container.read_container(Path("test/profile-all.vqea").read_bytes())
entry = next(e for e in info["entries"] if e["path"] == "advanced/hdpi/splash.bin")
assert entry["stream"] is True, "stream flag missing"
assert entry["sha256"] == sys.argv[1], "chunked read hash differs from manifest"
print("STREAM_HASH_OK", entry["size"], "bytes")
EOF

# Same package installed twice: everything, then hdpi only.
APP_ROOT=/tmp/qeaf-install-root
rm -rf "$APP_ROOT"
QEAF_VERIFY_BIN="$PWD/qeaf-verify-host" QEAF_EXTRACT_BIN="$PWD/qeaf-extract-host" \
QEAF_APPS_ROOT="$APP_ROOT/all" \
    sh ../../rootfs-overlay/usr/bin/qeaf-install test/profile-all.vqea | grep -E "INSTALL-OK"
QEAF_VERIFY_BIN="$PWD/qeaf-verify-host" QEAF_EXTRACT_BIN="$PWD/qeaf-extract-host" \
QEAF_APPS_ROOT="$APP_ROOT/hdpi" \
    sh ../../rootfs-overlay/usr/bin/qeaf-install --profiles hdpi test/profile-all.vqea | \
    grep -E "EXTRACT |INSTALL-OK"
ALL_INST=$(du -sb "$APP_ROOT/all/"*/ | awk '{print $1}')
HD_INST=$(du -sb "$APP_ROOT/hdpi/"*/ | awk '{print $1}')
echo "installed all=$ALL_INST hdpi=$HD_INST"
test "$HD_INST" -lt "$ALL_INST"
test -e "$APP_ROOT/all/"*/advanced/xhdpi/splash.bin
test ! -e "$APP_ROOT/hdpi/"*/advanced/xhdpi/splash.bin
echo "PROFILE_INSTALL_OK"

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

