#!/bin/sh
set -e
cd "$(dirname "$0")"
BIN=$(mktemp -d)
trap 'rm -rf "$BIN"' EXIT
gcc -O2 -Wall -Wextra -o "$BIN/test-video-player" \
    test-video-player.c nova-video-player.c
"$BIN/test-video-player"
