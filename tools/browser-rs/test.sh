#!/bin/bash
# Unit tests (host) + optional smoke fetch of a real HTTPS page.
set -euo pipefail
cd "$(dirname "$0")"
# The JS mini-DOM keeps one global document, so tests run single-threaded.
cargo test --release -- --test-threads=1 "$@"
if [ "${SMOKE:-1}" = "1" ]; then
    BIN=target/release/nova-browser
    cargo build --release >/dev/null
    echo "== smoke: https://example.com"
    "$BIN" https://example.com | head -6
fi
