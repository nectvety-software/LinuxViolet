#!/bin/bash
# Host integration test for the nova-media session daemon. Builds a private
# daemon + client pair on a temp socket, then runs test-media.
set -euo pipefail
cd "$(dirname "$0")"

BIN=$(mktemp -d)
trap 'kill "${DPID:-0}" 2>/dev/null || true; rm -rf "$BIN"' EXIT

gcc -O1 -Wall -Wextra -o "$BIN/daemon" nova-media-daemon.c
gcc -O1 -Wall -Wextra -DNV_MEDIA_SOCKET="\"$BIN/sock\"" \
    -o "$BIN/test" test-media.c nova-media.c

"$BIN/daemon" --socket "$BIN/sock" --state "$BIN/state" --quiet &
DPID=$!
for _ in $(seq 100); do
    [ -S "$BIN/sock" ] && break
    sleep 0.05
done
[ -S "$BIN/sock" ] || { echo "daemon socket never appeared"; exit 1; }

"$BIN/test"
