#!/bin/bash
# ASan/UBSan sweep over the Phase 6 paths: valid signature, bad signature,
# valid delta, wrong base, corrupt patch, and truncations of every fixture.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
cd "$HERE" || exit 1
FIX=${QEAF_P6_FIXTURES:-/mnt/d/desktop-webapps/VQEAFEngine/crates/qeaf-format/tests/fixtures}
WORK=$(mktemp -d)
BIN="$WORK/qeaf-verify-asan"

# Build the instrumented verifier here instead of trusting a leftover /tmp copy
# (a WSL restart wipes /tmp and the sweep would then silently test nothing).
gcc -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -std=gnu11 \
    -Iinclude -Isrc -o "$BIN" src/qeaf-verify.c src/qeaf_crypto.c src/pkg_container.c \
    || { echo "PHASE6_SANITIZER_BUILD_FAILED"; exit 1; }
fails=0
cases=0

run() { # run <label> <expect-ok:1|0> -- <args...>
    local label=$1 expect=$2; shift 2
    cases=$((cases + 1))
    out=$("$BIN" "$@" 2>&1)
    rc=$?
    if printf '%s' "$out" | grep -qE "AddressSanitizer|runtime error|LeakSanitizer"; then
        echo "SANITIZER $label"; printf '%s\n' "$out" | head -20; fails=$((fails + 1)); return
    fi
    if [ "$expect" = "1" ] && [ $rc -ne 0 ]; then
        echo "UNEXPECTED-FAIL $label"; printf '%s\n' "$out" | head -5; fails=$((fails + 1))
    fi
    if [ "$expect" = "0" ] && [ $rc -eq 0 ]; then
        echo "UNEXPECTED-PASS $label"; fails=$((fails + 1))
    fi
}

cp "$FIX/container_signed.qeapp" "$WORK/signed.qeapp"
cp "$FIX/container_delta.vqea" "$WORK/delta.vqea"
cp "$FIX/container_delta_base.vqea" "$WORK/base.vqea"
cp "$FIX/container_delta_target.vqea" "$WORK/target.vqea"

run signed 1 "$WORK/signed.qeapp"
run delta-verify 1 "$WORK/delta.vqea"
run delta-apply 1 "$WORK/delta.vqea" --apply-delta "$WORK/base.vqea" -o "$WORK/out.vqea"
run delta-wrong-base 0 "$WORK/delta.vqea" --apply-delta "$WORK/target.vqea"
run delta-missing-base 0 "$WORK/delta.vqea" --apply-delta "$WORK/nope.vqea"
run patch-self 0 "$WORK/delta.vqea" --apply-delta "$WORK/base.vqea" -o /nonexistent/dir/out

# Truncate and corrupt both fixtures at many lengths and offsets.
for src in signed.qeapp delta.vqea; do
    size=$(stat -c %s "$WORK/$src")
    for cut in 0 4 63 64 100 200 512 1000 2000 4000 $((size - 200)) $((size - 65)) $((size - 64)) $((size - 1)); do
        if [ "$cut" -le 0 ] || [ "$cut" -ge "$size" ]; then continue; fi
        head -c "$cut" "$WORK/$src" > "$WORK/cut.bin"
        cases=$((cases + 1))
        out=$("$BIN" "$WORK/cut.bin" 2>&1)
        if printf '%s' "$out" | grep -qE "AddressSanitizer|runtime error|LeakSanitizer"; then
            echo "SANITIZER truncate $src $cut"; printf '%s\n' "$out" | head -20
            fails=$((fails + 1))
        fi
    done
    for off in 0 10 40 100 300 700 1500 2600; do
        cp "$WORK/$src" "$WORK/flip.bin"
        python3 - "$WORK/flip.bin" "$off" <<'EOF'
import sys
path, off = sys.argv[1], int(sys.argv[2])
data = bytearray(open(path, "rb").read())
if off < len(data):
    data[off] ^= 0xFF
open(path, "wb").write(bytes(data))
EOF
        cases=$((cases + 1))
        out=$("$BIN" "$WORK/flip.bin" 2>&1)
        rc=$?
        if printf '%s' "$out" | grep -qE "AddressSanitizer|runtime error|LeakSanitizer"; then
            echo "SANITIZER flip $src $off"; printf '%s\n' "$out" | head -20
            fails=$((fails + 1))
        elif [ $rc -eq 0 ] && [ "$off" -lt 300 ]; then
            echo "NOTE flipped $src offset $off still verifies (header reserved byte)"
        fi
    done
done

# Random patch bytes through the pure applier via a truncated delta payload.
for i in $(seq 1 40); do
    python3 - "$FIX/container_delta.vqea" "$WORK/rand.vqea" "$i" <<'EOF'
import random, struct, sys, zlib
src, dst, seed = sys.argv[1], sys.argv[2], int(sys.argv[3])
random.seed(seed)
data = bytearray(open(src, "rb").read())
payload_off = struct.unpack_from("<Q", data, 32)[0]
payload_len = struct.unpack_from("<Q", data, 40)[0]
for _ in range(random.randint(1, 6)):
    pos = payload_off + random.randrange(payload_len)
    data[pos] = random.randrange(256)
crc = zlib.crc32(bytes(data[payload_off:payload_off + payload_len])) & 0xFFFFFFFF
struct.pack_into("<I", data, len(data) - 64 + 8, crc)
struct.pack_into("<I", data, len(data) - 64 + 48, 0)
struct.pack_into("<I", data, len(data) - 64 + 48,
                 zlib.crc32(bytes(data[-64:])) & 0xFFFFFFFF)
open(dst, "wb").write(bytes(data))
EOF
    cases=$((cases + 1))
    out=$("$BIN" "$WORK/rand.vqea" --apply-delta "$WORK/base.vqea" 2>&1)
    if printf '%s' "$out" | grep -qE "AddressSanitizer|runtime error|LeakSanitizer"; then
        echo "SANITIZER fuzz seed $i"; printf '%s\n' "$out" | head -20
        fails=$((fails + 1))
    fi
done

rm -rf "$WORK"
echo "PHASE6_SANITIZER cases=$cases fails=$fails"
[ "$fails" -eq 0 ] || exit 1
