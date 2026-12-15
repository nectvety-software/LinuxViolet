#!/bin/sh
# Host unit test for nova-music-player: no sound card, fake mpg123/aplay.
set -e
cd "$(dirname "$0")"
BIN=$(mktemp -d)
trap 'rm -rf "$BIN"' EXIT
gcc -O2 -Wall -Wextra -pthread -o "$BIN/test-music-player" \
    test-music-player.c nova-music-player.c -lm
"$BIN/test-music-player"
