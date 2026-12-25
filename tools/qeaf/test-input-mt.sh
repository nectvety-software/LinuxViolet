#!/bin/bash
# Build and run the qeaf-run touch arbitration unit test on the host (Linux/WSL).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
cd "$HERE"
OUT=${TMPDIR:-/tmp}/test_input_mt
gcc -O1 -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable \
    -Iinclude -I../ui-kit -I../vqg/engine \
    -o "$OUT" test_input_mt.c \
    src/qeaf_host.c src/qeaf_gpu_ipc.c src/qen_loader.c src/pkg_container.c \
    src/pkg_caps.c src/pkg_select.c src/qeaf_crypto.c \
    ../ui-kit/nova-ui.c ../ui-kit/nova-volume.c ../ui-kit/nova-gesture.c \
    ../ui-kit/nova-home-indicator.c ../ui-kit/nova-status.c ../ui-kit/nova-clipboard.c \
    ../ui-kit/nova-kb.c ../ui-kit/nova-alert.c ../ui-kit/nova-media-volume.c \
    ../ui-kit/nova-scroll.c ../ui-kit/nova-flashlight.c -lm
"$OUT"
