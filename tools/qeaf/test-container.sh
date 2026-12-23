#!/bin/bash
# Phase 0 gate for the VQEAF Container Format v1.0 shared header.
#
#   1. tools/qeaf/include/qeaf_container.h is byte-for-byte the VQEAFEngine SDK
#      copy (framework/application_api).
#   2. The header compiles freestanding (no libc calls, -Wall -Wextra -Werror)
#      for x86_64 and aarch64 with -mstrict-align.
#   3. The little-endian helpers, the 64-byte header layout and the 64-byte
#      trailer layout pass their unit tests natively and under qemu-aarch64.
#
# Usage: tools/qeaf/test-container.sh
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ENGINE=${VQEAFENGINE:-/mnt/d/desktop-webapps/VQEAFEngine}
SRC_HEADER="$ENGINE/framework/application_api/qeaf_container.h"
INC="$HERE/include"
TEST="$HERE/test/test-qeaf-container.c"
CC_X86=${CC_X86_64:-gcc}
CC_ARM64=${CC_ARM64:-aarch64-linux-gnu-gcc-12}
QEMU=${QEMU_AARCH64:-qemu-aarch64}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/qeaf-container.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
fail=0

echo "== header mirror =="
if [ ! -f "$SRC_HEADER" ]; then
    echo "MISSING $SRC_HEADER" >&2
    exit 1
fi
if [ ! -f "$INC/qeaf_container.h" ]; then
    echo "MISSING $INC/qeaf_container.h" >&2
    exit 1
fi
if cmp -s "$SRC_HEADER" "$INC/qeaf_container.h"; then
    echo "mirror: qeaf_container.h identical ($(wc -c < "$SRC_HEADER") bytes)"
else
    echo "DIFF qeaf_container.h vs $SRC_HEADER" >&2
    fail=1
fi

echo "== freestanding compile =="
COMMON=(-std=c11 -ffreestanding -fPIC -fno-stack-protector -fno-jump-tables
        -O2 -Wall -Wextra -Werror)
# The probe uses every wire helper and both pack/unpack paths so a helper that
# silently needs libc (or misbehaves under -mstrict-align) fails the build.
cat > "$TMP/probe.c" <<'EOF'
#include "qeaf_container.h"

uint32_t qeaf_container_probe(const uint8_t *in, uint8_t *out)
{
    qeaf_container_header_t hdr;
    qeaf_container_trailer_t trl;
    uint32_t sum = 0;

    qeaf_container_header_init(&hdr, QEAF_CONTAINER_TYPE_APP);
    hdr.payload_size = qeaf_get_u64le(in);
    qeaf_container_header_pack(out, &hdr);
    qeaf_container_header_unpack(out, &hdr);

    qeaf_container_trailer_init(&trl);
    trl.payload_crc32 = qeaf_get_u32le(in + 1);
    qeaf_container_trailer_pack(out + QEAF_CONTAINER_HEADER_SIZE, &trl);
    qeaf_container_trailer_unpack(out + QEAF_CONTAINER_HEADER_SIZE, &trl);

    qeaf_put_u16le(out, qeaf_get_u16le(in + 3));
    sum += hdr.type_id + trl.payload_crc32 + (uint32_t)hdr.payload_size;
    sum += (uint32_t)qeaf_container_has_magic(in, 64);
    sum += (uint32_t)qeaf_container_has_trailer_magic(in + 60, 4);
    return sum + (uint32_t)qeaf_container_status_name(QEAF_CONTAINER_E_HEADER)[0];
}
EOF

probe_arch() {
    local cc=$1 label=$2; shift 2
    if ! command -v "$cc" >/dev/null 2>&1; then
        echo "skip: $label compiler '$cc' not found" >&2
        return 0
    fi
    if "$cc" "${COMMON[@]}" "$@" -fsyntax-only -I "$INC" "$TMP/probe.c" \
            2>"$TMP/err-$label"; then
        echo "freestanding: $label header OK"
    else
        echo "COMPILE_FAIL $label" >&2
        cat "$TMP/err-$label" >&2
        fail=1
    fi
}
probe_arch "$CC_X86" x86_64
probe_arch "$CC_ARM64" aarch64 -mstrict-align

echo "== unit tests =="
run_native() {
    if ! command -v "$CC_X86" >/dev/null 2>&1; then
        echo "skip: x86_64 unit test (no compiler)" >&2
        return 0
    fi
    if ! "$CC_X86" -std=c11 -O2 -Wall -Wextra -Werror -I "$INC" \
            -o "$TMP/test-x86_64" "$TEST"; then
        echo "BUILD_FAIL x86_64 unit test" >&2
        fail=1
        return 0
    fi
    if "$TMP/test-x86_64"; then
        echo "unit test x86_64: PASS"
    else
        echo "unit test x86_64: FAIL" >&2
        fail=1
    fi
}
run_arm64() {
    if ! command -v "$CC_ARM64" >/dev/null 2>&1; then
        echo "skip: aarch64 unit test (no cross compiler)" >&2
        return 0
    fi
    # -static so qemu-user needs no cross sysroot; -mstrict-align is what the
    # device binary uses, so an unaligned load would be a real SIGBUS there.
    if ! "$CC_ARM64" -std=c11 -O2 -Wall -Wextra -Werror -mstrict-align -static \
            -I "$INC" -o "$TMP/test-aarch64" "$TEST"; then
        echo "BUILD_FAIL aarch64 unit test" >&2
        fail=1
        return 0
    fi
    echo "aarch64 unit test: built (strict-align)"
    if ! command -v "$QEMU" >/dev/null 2>&1; then
        echo "skip: aarch64 unit test run (no $QEMU)" >&2
        return 0
    fi
    if "$QEMU" "$TMP/test-aarch64"; then
        echo "unit test aarch64 (qemu): PASS"
    else
        echo "unit test aarch64 (qemu): FAIL" >&2
        fail=1
    fi
}
run_native
run_arm64

if [ "$fail" -ne 0 ]; then
    echo "CONTAINER_PHASE0_FAILED" >&2
    exit 1
fi
echo "CONTAINER_PHASE0_OK"
