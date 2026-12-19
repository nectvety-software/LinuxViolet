#!/bin/bash
# Host smoke test for nova-serviced + nova-service-cli over the Unix socket.
# Starts real short-lived services (/bin/sleep), drives them with the CLI and
# checks graceful shutdown. Nothing outside a temp directory is touched.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE=$ROOT/native
BIN=${1:-$NATIVE/target/x86_64-unknown-linux-gnu/debug}
[ -x "$BIN/nova-serviced" ] || { echo "missing $BIN/nova-serviced"; exit 1; }
[ -x "$BIN/nova-service-cli" ] || { echo "missing $BIN/nova-service-cli"; exit 1; }

TMP=$(mktemp -d /tmp/nova-service-test.XXXXXX)
SPID=""
cleanup() {
    if [ -n "$SPID" ]; then kill "$SPID" 2>/dev/null || true; fi
    rm -rf "$TMP"
}
trap cleanup EXIT
mkdir -p "$TMP/services"
cat > "$TMP/services/a.toml" <<'EOF'
[service]
name = "a"
exec = "/bin/sleep"
args = "1.5"
restart = "never"
EOF
cat > "$TMP/services/b.toml" <<'EOF'
[service]
name = "b"
exec = "/bin/sleep"
args = "0.8"
after = "a"
restart = "never"
EOF

"$BIN/nova-serviced" --config "$TMP/services" --socket "$TMP/service.sock" \
    --log "$TMP/serviced.log" &
SPID=$!
for _ in $(seq 1 50); do
    [ -S "$TMP/service.sock" ] && break
    sleep 0.1
done
[ -S "$TMP/service.sock" ] || { echo "socket did not appear"; exit 1; }

CLI=("$BIN/nova-service-cli" --socket "$TMP/service.sock")
fail() { echo "FAIL: $*"; exit 1; }

LIST=$("${CLI[@]}" list)
echo "$LIST" | grep -q "^a " || fail "a not listed"
echo "$LIST" | grep -q "^b " || fail "b not listed"
"${CLI[@]}" status a | grep -q "running" || fail "a not running"
"${CLI[@]}" stop a | grep -q "ok: stop a" || fail "stop a"
"${CLI[@]}" status a | grep -q "stopped" || fail "a not stopped"
"${CLI[@]}" start a | grep -q "ok: start a" || fail "start a"
"${CLI[@]}" restart b | grep -q "ok: restart b" || fail "restart b"
LIST=$("${CLI[@]}" list)
echo "$LIST" | grep -q "^b .*running" || fail "b not running after restart"

kill -TERM "$SPID"
wait "$SPID"
SPID=""
grep -q "shutting down" "$TMP/serviced.log" || fail "no shutdown log"
grep -q "all services stopped" "$TMP/serviced.log" || fail "no sync log"
echo "NOVA_SERVICE_SMOKE_PASS"
