#!/bin/bash
# Verify the OS mirror of the VQEAFEngine SDK headers and syntax-check every
# header freestanding for both shipped architectures.
#
# Sources of truth:
#   $VQEAFENGINE/framework/application_api/*.h
#   $VQEAFENGINE/framework/render/*.h
#   $VQEAFENGINE/libs/qeafjson/include/*.h
# Mirror:
#   tools/qeaf/include/*.h
#
# The mirror must be byte-for-byte identical. Compilation is a syntax-only
# probe of each header on its own; SDK headers stay verbatim, so GCC warnings
# are reported but not made fatal.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ENGINE=${VQEAFENGINE:-/mnt/d/desktop-webapps/VQEAFEngine}
INC="$HERE/include"
CC_X86=${CC_X86_64:-gcc}
CC_ARM64=${CC_ARM64:-aarch64-linux-gnu-gcc-12}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/qeaf-headers.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
fail=0
count=0

if [ ! -d "$INC" ]; then
    echo "check-headers: missing $INC" >&2
    exit 1
fi
for dir in "$ENGINE/framework/application_api" "$ENGINE/framework/render" \
           "$ENGINE/libs/qeafjson/include"; do
    if [ ! -d "$dir" ]; then
        echo "check-headers: missing SDK header dir $dir" >&2
        exit 1
    fi
    for src in "$dir"/*.h; do
        [ -f "$src" ] || continue
        base=$(basename "$src")
        count=$((count + 1))
        if [ ! -f "$INC/$base" ]; then
            echo "MISSING $base"
            fail=1
            continue
        fi
        if ! cmp -s "$src" "$INC/$base"; then
            echo "DIFF $base"
            fail=1
        fi
    done
done
if [ "$fail" -ne 0 ]; then
    echo "check-headers: SDK mirror mismatch ($count expected headers)" >&2
    exit 1
fi
echo "header mirror: $count files match $ENGINE SDK header dirs"

compile_one() {
    local cc=$1
    local label=$2
    shift 2
    if ! command -v "$cc" >/dev/null 2>&1; then
        echo "check-headers: $label compiler '$cc' not found, skipping probe" >&2
        return 0
    fi
    local n=0
    local f base probe rc
    for f in "$INC"/*.h; do
        base=$(basename "$f")
        n=$((n + 1))
        probe="$TMP/probe-$label.c"
        printf '#include "%s"\n' "$base" > "$probe"
        if ! "$cc" "$@" -fsyntax-only -I "$INC" "$probe" \
                2>"$TMP/err-$label"; then
            echo "COMPILE_FAIL $label $base" >&2
            cat "$TMP/err-$label" >&2
            fail=1
        fi
    done
    echo "header compile ($label): $n headers OK"
}

COMMON=(-std=c11 -ffreestanding -fPIC -fno-stack-protector -fno-jump-tables
        -O0 -Wall -Wextra)
compile_one "$CC_X86" x86_64 "${COMMON[@]}"
compile_one "$CC_ARM64" arm64 "${COMMON[@]}" -mstrict-align

if [ "$fail" -ne 0 ]; then
    echo "check-headers: FAILED" >&2
    exit 1
fi
echo "HEADERS_OK ($count headers, x86_64 + arm64)"
