#!/bin/sh
set -u
chmod +x /tmp/nova-fm-daemon
/tmp/nova-fm-daemon >/tmp/nova-fm-daemon-test.log 2>&1 &
pid=$!
sleep 1
QEAF_HEADLESS=1 /usr/bin/qeaf-run /tmp/nova-fm-radio.vqg
rc=$?
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
cat /tmp/nova-fm-daemon-test.log
exit "$rc"
