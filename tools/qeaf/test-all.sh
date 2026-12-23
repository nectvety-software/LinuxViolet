#!/bin/bash
# Every gate for VQEAF Container Format v1.0, in one run.
#
#   ./tools/qeaf/test-all.sh
#
# Header parity -> container contract -> host runtime -> sanitizer -> Rust/Python
# SDK suites -> aarch64 packages under qemu (render snapshot + signature + delta)
# -> `qeaf validate` for both architectures. Nothing here needs a phone; the
# device-specific gates live in test-host.sh and run on aarch64 binaries too.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ENGINE=${QEAF_ENGINE:-/mnt/d/desktop-webapps/VQEAFEngine}
VIOLET_HEADER="$HERE/include/qeaf_container.h"
ENGINE_HEADER="$ENGINE/framework/application_api/qeaf_container.h"
TEMPLATE="$ENGINE/template_qeapp_native"
CLI="$ENGINE/sdk/cli/qeaf.py"
FIXTURES=${QEAF_P6_FIXTURES:-$ENGINE/crates/qeaf-format/tests/fixtures}
WORK=$(mktemp -d)
step=0
fail=0

banner() { step=$((step + 1)); echo; echo "== [$step] $1"; }
ok() { echo "   -> $1"; echo "$1" >> "$WORK/results.txt"; }
die() { echo "   !! $1"; echo "FAILED: $1" >> "$WORK/results.txt"; fail=$((fail + 1)); }

cd "$HERE" || exit 1

# ---------------------------------------------------------------- 1. header
banner "shared header: engine copy == LinuxViolet mirror"
if cmp -s "$ENGINE_HEADER" "$VIOLET_HEADER"; then
    ok "HEADER_MIRROR_OK"
else
    diff -u "$ENGINE_HEADER" "$VIOLET_HEADER" | head -20
    die "HEADER_MIRROR_DIFF"
fi
./check-headers.sh 2>/dev/null | grep -E "qeaf_container" || true

# ---------------------------------------------------------------- 2. contract
banner "container contract (Phase 0 gates, x86_64 + aarch64 -mstrict-align)"
if ./test-container.sh > "$WORK/container.log" 2>&1; then
    grep -E "QEAF_CONTAINER_TEST_PASS|unit test aarch64|CONTAINER_PHASE0_OK" "$WORK/container.log"
    ok "CONTAINER_CONTRACT_OK"
else
    tail -20 "$WORK/container.log"
    die "CONTAINER_CONTRACT_FAILED"
fi

# ---------------------------------------------------------------- 3. host
banner "host runtime, variants, profiles, signature, delta"
rm -f test/hello-host.vqea-run
if ./test-host.sh > "$WORK/host.log" 2>&1; then
    grep -E "_OK$|_PASS" "$WORK/host.log" | sed 's/^/   /'
    ok "HOST_GATES_OK"
else
    tail -25 "$WORK/host.log"
    die "HOST_GATES_FAILED"
fi

# ---------------------------------------------------------------- 4. sanitizer
banner "ASan/UBSan over the signature and delta paths"
if ./test-phase6-sanitizer.sh > "$WORK/sanitizer.log" 2>&1; then
    grep -E "PHASE6_SANITIZER" "$WORK/sanitizer.log"
    ok "SANITIZER_OK"
else
    tail -20 "$WORK/sanitizer.log"
    die "SANITIZER_FAILED"
fi

# ---------------------------------------------------------------- 5. Rust
banner "Rust: reader, ed25519, header parity, whole workspace"
if cargo test --manifest-path "$ENGINE/Cargo.toml" --workspace > "$WORK/rust.log" 2>&1; then
    grep -cE "^test result: ok" "$WORK/rust.log" | xargs -I{} echo "   suites ok: {}"
    grep -E "test result: FAILED" "$WORK/rust.log" && die "RUST_FAILED"
    ok "RUST_WORKSPACE_OK"
else
    grep -E "^(error|failures:)" -A 6 "$WORK/rust.log" | head -30
    die "RUST_WORKSPACE_FAILED"
fi

# ---------------------------------------------------------------- 6. Python
banner "Python writer golden (byte-for-byte fixtures)"
if python3 "$ENGINE/crates/qeaf-format/tests/test_container_writer.py" > "$WORK/python.log" 2>&1; then
    grep -E "QEAF_CONTAINER_WRITER_PASS" "$WORK/python.log"
    ok "PYTHON_WRITER_OK"
else
    grep -E "FAIL|Traceback" -A 5 "$WORK/python.log" | head -25
    die "PYTHON_WRITER_FAILED"
fi

# ---------------------------------------------------------------- 7. aarch64
banner "aarch64: build tools, render snapshot ZIP vs v1.0, signature + delta"
arm_fail=0
./build.sh "$WORK/qeaf-run-arm" > "$WORK/build-run.log" 2>&1 || arm_fail=1
./build-verify.sh "$WORK/qeaf-verify-arm" > "$WORK/build-verify.log" 2>&1 || arm_fail=1
./build-extract.sh "$WORK/qeaf-extract-arm" > "$WORK/build-extract.log" 2>&1 || arm_fail=1
if [ "$arm_fail" != 0 ]; then
    tail -15 "$WORK/build-run.log" "$WORK/build-verify.log" "$WORK/build-extract.log"
    die "ARM_BUILD_FAILED"
else
    ok "ARM_TOOLS_BUILT"
    rm -rf test/app-arm
    mkdir -p test/app-arm/native/arm64 test/app-arm/assets
    cp "$TEMPLATE/assets/icon.rgba" test/app-arm/assets/icon.rgba
    python3 make-qen.py "$TEMPLATE/src" test/app-arm/native/arm64/app.qen --arch arm64 \
        > "$WORK/arm-qen.log" 2>&1
    python3 - <<'EOF'
import json
manifest = {"format": "qeapp", "format_version": 2, "abi_version": 6,
            "runtime": "native", "id": "org.novalinux.hello", "name": "Hello QEAF",
            "version": "1.0.0", "min_os": "0.3.0", "entry": "native/arm64/app.qen",
            "icon": "assets/icon.rgba", "architecture": ["arm64"],
            "permissions": ["ui.display", "input.receive"], "dependencies": []}
open("test/app-arm/manifest.json", "w").write(json.dumps(manifest, indent=2) + "\n")
EOF
    python3 - <<'EOF'
import sys
from pathlib import Path
sys.path.insert(0, ".")
from make_test_packages import zip_tree
zip_tree(Path("test/app-arm"), Path("test/hello-host-arm.qeapp"))
EOF
    # A signed ZIP is what `qeaf validate` expects for the legacy layout, and
    # signing first means the v1.0 box is written from a real package.
    python3 "$CLI" sign test/hello-host-arm.qeapp > "$WORK/arm-sign.log" 2>&1 \
        || { cat "$WORK/arm-sign.log"; die "ARM_SIGN_FAILED"; }
    python3 "$CLI" container test/hello-host-arm.qeapp --output "$WORK/arm-v1.qeapp" \
        > "$WORK/arm-container.log" 2>&1 || { cat "$WORK/arm-container.log"; die "ARM_CONTAINER_WRITE_FAILED"; }
    QEAF_HEADLESS=1 QEAF_SNAPSHOT="$WORK/arm-zip.ppm" \
        qemu-aarch64 "$WORK/qeaf-run-arm" test/hello-host-arm.qeapp > "$WORK/arm-zip.log" 2>&1 \
        || { tail -5 "$WORK/arm-zip.log"; die "ARM_ZIP_RUN_FAILED"; }
    QEAF_HEADLESS=1 QEAF_SNAPSHOT="$WORK/arm-v1.ppm" \
        qemu-aarch64 "$WORK/qeaf-run-arm" "$WORK/arm-v1.qeapp" > "$WORK/arm-v1.log" 2>&1 \
        || { tail -5 "$WORK/arm-v1.log"; die "ARM_V1_RUN_FAILED"; }
    if cmp -s "$WORK/arm-zip.ppm" "$WORK/arm-v1.ppm"; then
        ok "ARM_CONTAINER_RENDER_MATCH"
    else
        die "ARM_CONTAINER_RENDER_DIFF"
    fi

    # Same aarch64 verifier the device ships: signature + delta fixtures.
    if [ -d "$FIXTURES" ]; then
        if "$WORK/qeaf-verify-arm" "$FIXTURES/container_signed.qeapp" > "$WORK/arm-verify.log" 2>&1 &&
           grep -q "^VERIFY signed=ed25519" "$WORK/arm-verify.log"; then
            ok "ARM_SIGNED_VERIFY_OK"
        else
            tail -5 "$WORK/arm-verify.log"; die "ARM_SIGNED_VERIFY_FAILED"
        fi
        if "$WORK/qeaf-verify-arm" "$FIXTURES/container_delta.vqea" \
                --apply-delta "$FIXTURES/container_delta_base.vqea" \
                -o "$WORK/arm-rebuilt.vqea" > "$WORK/arm-delta.log" 2>&1 &&
           cmp -s "$WORK/arm-rebuilt.vqea" "$FIXTURES/container_delta_target.vqea"; then
            ok "ARM_DELTA_APPLY_MATCH"
        else
            tail -5 "$WORK/arm-delta.log"; die "ARM_DELTA_APPLY_FAILED"
        fi
    else
        echo "   (skipped aarch64 signature/delta: $FIXTURES missing)"
    fi
fi

# ---------------------------------------------------------------- 8. validate
banner "qeaf validate: arm64 and x86_64 packages, both layouts"
val_fail=0
python3 "$CLI" sign test/hello-host.qeapp > "$WORK/x86-sign.log" 2>&1 || val_fail=1
python3 "$CLI" validate test/hello-host-arm.qeapp > "$WORK/val-arm-zip.log" 2>&1 || val_fail=1
python3 "$CLI" validate "$WORK/arm-v1.qeapp" > "$WORK/val-arm-v1.log" 2>&1 || val_fail=1
python3 "$CLI" validate test/hello-host.qeapp > "$WORK/val-x86-zip.log" 2>&1 || val_fail=1
python3 "$CLI" validate test/hello-host-v1.qeapp > "$WORK/val-x86-v1.log" 2>&1 || val_fail=1
if [ -d "$FIXTURES" ]; then
    python3 "$CLI" validate "$FIXTURES/container_signed.qeapp" > /dev/null 2>&1 || val_fail=1
    python3 "$CLI" validate "$FIXTURES/container_delta.vqea" > /dev/null 2>&1 || val_fail=1
fi
if [ "$val_fail" = 0 ]; then
    grep -h "valid" "$WORK"/val-*.log | sed 's/^/   /'
    ok "VALIDATE_BOTH_ARCHES_OK"
else
    cat "$WORK"/val-*.log | head -20
    die "VALIDATE_FAILED"
fi

# ---------------------------------------------------------------- summary
echo
echo "== summary ($step groups)"
cat "$WORK/results.txt" | sed 's/^/   /'
rm -rf "$WORK"
if [ "$fail" != 0 ]; then
    echo "TEST_ALL_FAILED $fail group(s)"
    exit 1
fi
echo "TEST_ALL_OK"
