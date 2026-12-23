#!/bin/bash
# Host test for NovaFiles copy/cut/paste against the shared clipboard.
#   bash tools/files/test-paste-host.sh
# Builds the app together with its preview stubs (tools/files/preview.c) so the
# static paste_clipboard_to() can be called directly, then runs the harness in
# tools/files/test-paste-host.c. Uses a temporary NOVA_STATE_DIR.
set -euo pipefail
cd "$(dirname "$0")/../.."
sed -n '1,211p' tools/files/preview.c > /tmp/nf_paste_test.c
cat tools/files/test-paste-host.c >> /tmp/nf_paste_test.c
gcc -O1 -I tools/files -I tools/ui-kit -I tools/camera -o /tmp/nf_paste_test 	/tmp/nf_paste_test.c tools/ui-kit/nova-status.c tools/ui-kit/nova-kb.c 	tools/ui-kit/nova-clipboard.c tools/ui-kit/nova-copypaste.c 	tools/ui-kit/nova-copypaste-ui.c tools/ui-kit/nova-home-indicator.c \
	\
	tools/ui-kit/nova-sel.c -lm
/tmp/nf_paste_test
