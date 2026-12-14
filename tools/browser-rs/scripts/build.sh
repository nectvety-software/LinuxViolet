#!/bin/sh
# Cross-build nova-browser (Rust, aarch64, static-pie).
# Requires: rustup target aarch64-unknown-linux-gnu, aarch64-linux-gnu-gcc-12,
# aarch64-linux-gnu-ar, and the LinuxViolet source tree (ui-kit, vqg).
set -e
cd "$(dirname "$0")/.."
cargo build --release --target aarch64-unknown-linux-gnu
BIN=target/aarch64-unknown-linux-gnu/release/nova-browser
file "$BIN"
ls -la "$BIN"
sha256sum "$BIN"
