#!/bin/bash
# Host test for the shared selection/clipboard bridge (nova-sel.c).
#   bash tools/ui-kit/test-sel-host.sh
# Runs the same checks twice: with the Rust engine (libnova_selection.so) and
# with NOVA_SEL_LIB pointing nowhere, to cover the fallback path.
set -euo pipefail
cd "$(dirname "$0")/../.."
SO=tools/selection-rs/target/release/libnova_selection.so
if [ ! -f "$SO" ]; then
	echo "building the selection engine..." >&2
	( cd tools/selection-rs && cargo build --release )
fi
gcc -O1 -I tools/ui-kit -o /tmp/nvsel-test tools/ui-kit/test-sel-host.c 	tools/ui-kit/nova-sel.c tools/ui-kit/nova-clipboard.c -ldl
echo '--- with engine ---'
NOVA_SEL_LIB="$PWD/$SO" /tmp/nvsel-test
echo '--- fallback ---'
NOVA_SEL_LIB=/nonexistent/libnova_selection.so /tmp/nvsel-test
