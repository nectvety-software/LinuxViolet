#!/bin/bash
# Host test suite: all vendored driver crates + drv-os unit tests + C ABI
# smoke test + CLI/JSON/serve smoke.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")" && pwd)
cd "$ROOT"

cargo test --workspace --quiet
cargo build --release -p drv-os --lib --bin nova-drives

gcc -O2 -Wall -Wextra -I include tests/ffi_smoke.c \
    target/release/libnova_drives.a -lpthread -ldl -lm \
    -o /tmp/nova-drives-ffi-smoke
/tmp/nova-drives-ffi-smoke

BIN=target/release/nova-drives
$BIN --json hal | grep -q '"count":27'
$BIN --json fw manifest | grep -q 'adsp.mdt'
$BIN --json fw inspect "$BIN" | grep -q '"kind":"elf"'
$BIN --json gnss '$GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*59' | grep -q '"has_fix":true'
$BIN --json sms decode 00040b914819325476f800004160102100701205e8329bfd06 | grep -q '"text":"hello"'
$BIN --json sms encode '+84912345678' hello | grep -q '"pdu_hex"'
$BIN --json ir nec 4 8 | grep -q '"decoded":{"addr":4,"cmd":8}'
$BIN --json qmi 0003002600070001040007000000 | grep -q '"message_id":38'
$BIN --json battery 4000 -300 1000 4000 | grep -q '"percent"'
$BIN --json charger 25 dcp | grep -q '"jeita":"normal"'
$BIN --json rotation 900 0 1 | grep -q '"orientation":"landscape"'
$BIN --json cpufreq big 1500000 | grep -q '"selected_khz":1363200'
printf 'version\nfw manifest\nrotation 0 900 1\nquit\n' | $BIN serve | grep -q '"orientation":"portrait"'
printf 'bogus-command\nquit\n' | $BIN serve | grep -q '"ok":false'
echo "DRIVES_OS_HOST_OK"
