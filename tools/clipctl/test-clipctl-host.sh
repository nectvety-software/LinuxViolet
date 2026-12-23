#!/bin/sh
# Host test for the OS-wide clipboard trigger channel (nova-clip).
#
#   bash tools/clipctl/test-clipctl-host.sh
#
# Needs a host gcc; runs entirely inside a throwaway NOVA_STATE_DIR.
set -e

root=$(cd "$(dirname "$0")/../.." && pwd)
bin=${CLIPCTL_BIN:-/tmp/nova-clip-test}
state=$(mktemp -d)
trap 'rm -rf "$state"' EXIT
export NOVA_STATE_DIR="$state"

step=0
ok() { step=$((step + 1)); echo "ok $step - $1"; }
fail() { echo "FAIL $3: $1 (got '$2')"; exit 1; }

if [ -z "$CLIPCTL_BIN" ]; then
	gcc -O1 -Wall -Wextra -o "$bin" "$root/tools/clipctl/clipctl.c" \
		"$root/tools/ui-kit/nova-clipboard.c"
fi
clip() { "$bin" "$@"; }

clip add-text "hello clipboard"
got=$(clip list | wc -l | tr -d ' ')
[ "$got" = "1" ] && ok "add-text creates one entry" || fail "entry count" "$got" 1

got=$(clip text 0)
[ "$got" = "hello clipboard" ] && ok "text 0 returns the payload" || fail "text 0" "$got" 2

got=$(clip list | cut -f2)
[ "$got" = "text" ] && ok "kind is reported as text" || fail "kind" "$got" 3

clip copy
[ -f "$state/clipboard.d/cmd" ] && ok "copy queues a request" || fail "cmd file" "missing" 4
got=$(clip take)
[ "$got" = "1" ] && ok "take returns COPY" || fail "take copy" "$got" 5
got=$(clip take)
[ "$got" = "0" ] && ok "take is one-shot" || fail "take again" "$got" 6

clip paste
got=$(clip take)
[ "$got" = "3" ] && ok "paste maps to PASTE" || fail "take paste" "$got" 7

clip select-all
got=$(clip take)
[ "$got" = "4" ] && ok "select-all maps to SELECT_ALL" || fail "take select-all" "$got" 8

clip cut
got=$(clip take)
[ "$got" = "2" ] && ok "cut maps to CUT" || fail "take cut" "$got" 9

# A request nobody consumed is dropped after 5 s instead of firing later.
clip paste
touch -d '10 seconds ago' "$state/clipboard.d/cmd" 2>/dev/null ||
	touch -t "$(date -d '10 seconds ago' +%Y%m%d%H%M.%S)" "$state/clipboard.d/cmd"
got=$(clip take)
[ "$got" = "0" ] && ok "stale request is dropped" || fail "stale take" "$got" 10
[ ! -f "$state/clipboard.d/cmd" ] && ok "stale request file removed" || fail "stale file" "present" 11

# pick re-adds an entry as the newest (Win+V behaviour) and can paste it.
clip add-text "second"
before=$(clip list | head -1 | cut -f3)
got=$(clip pick 1 --paste)
[ "$got" = "" ] || fail "pick exit" "$got" 12
newest=$(clip list | head -1 | cut -f3)
[ "$newest" = "hello clipboard" ] && ok "pick promotes the chosen entry" || fail "promote" "$newest" 13
got=$(clip take)
[ "$got" = "3" ] && ok "pick --paste queues PASTE" || fail "pick paste" "$got" 14
n=$(clip list | wc -l | tr -d ' ')
[ "$n" = "2" ] && ok "identical pick dedups instead of duplicating" || fail "history size" "$n" 15

clip clear
got=$(clip list | wc -l | tr -d ' ')
[ "$got" = "0" ] && ok "clear empties the history" || fail "clear" "$got" 16

echo "CLIPCTL OK ($step checks)"
