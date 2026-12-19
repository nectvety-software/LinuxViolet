#!/bin/bash
# Host smoke test for nova-init: supervision, dependency order, restart
# limit, recovery hook and signal-driven shutdown. Runs as a normal process
# (--test), never as PID 1, and mounts nothing.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
BIN=${1:-$NATIVE/target/x86_64-unknown-linux-gnu/debug/nova-init}
[ -x "$BIN" ] || { echo "missing $BIN (cargo build --target x86_64-unknown-linux-gnu)"; exit 1; }

LOG=/tmp/nova-init-test.log
rm -f "$LOG"
"$BIN" --test --no-mount --config "$NATIVE/tests/init-test.toml" --exit-after 1500

for pat in "service first: start" "service second: start" \
           "service boom: exited exit=1" "service retry: restart #1" \
           "restart limit reached" "test deadline reached"; do
    grep -q "$pat" "$LOG" || { echo "MISSING: $pat"; cat "$LOG"; exit 1; }
done

# Dependency order: first is started before second.
python3 - "$LOG" <<'EOF'
import sys
text = open(sys.argv[1]).read()
assert text.index("service first: start") < text.index("service second: start")
print("order ok")
EOF

# Graceful SIGTERM while a long service is still running.
rm -f "$LOG"
"$BIN" --test --no-mount --config "$NATIVE/tests/init-test.toml" --exit-after 5000 &
PID=$!
sleep 0.4
kill -TERM "$PID"
wait "$PID"
grep -q "shutdown requested by signal" "$LOG" || { echo "no shutdown log"; cat "$LOG"; exit 1; }
grep -q "services stopped, filesystems synced" "$LOG"

# Recovery hook: critical failure -> recovery command -> exit 1.
RLOG=/tmp/nova-init-recovery.log
rm -f "$RLOG"
set +e
"$BIN" --test --no-mount --config "$NATIVE/tests/init-recovery.toml" --exit-after 3000
RC=$?
set -e
[ "$RC" -eq 1 ] || { echo "recovery exit code $RC != 1"; cat "$RLOG"; exit 1; }
grep -q "recovery command exited" "$RLOG"
grep -q "recovery exited, shutting down" "$RLOG"

echo "NOVA_INIT_SMOKE_PASS"
