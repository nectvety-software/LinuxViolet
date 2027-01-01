#!/bin/sh
# Build nova-firefox — harness Firefox không dùng Alpine (ELF tĩnh aarch64-musl).
# Chạy trên PC (Git Bash) từ gốc repo LinuxViolet:
#   sh tools/firefox-harness-rs/build.sh
# Yêu cầu: cargo + target aarch64-unknown-linux-musl (linker rust-lld đi kèm
# toolchain, khai báo trong .cargo/config.toml của crate — không cần cc/gcc).
set -e
HERE=tools/firefox-harness-rs
PATH="/c/Users/doxuanhop/.cargo/bin:$PATH"
export PATH

BIN="$HERE/target/aarch64-unknown-linux-musl/release/nova-firefox"

# 1) Test logic thuần trên host (core.rs: xorg.conf, parse xrandr, mountinfo...).
(cd "$HERE" && cargo test --lib --quiet)

# 2) Build ELF tĩnh cho điện thoại (aarch64 musl, không interpreter).
(cd "$HERE" && cargo build --release --target aarch64-unknown-linux-musl)
ls -l "$BIN"
