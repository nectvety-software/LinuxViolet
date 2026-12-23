#!/bin/sh
# Host test for nv_clip_os, the glue every app uses for the OS clipboard.
#
#   bash tools/ui-kit/test-clipos-host.sh
set -e
cd "$(dirname "$0")/../.."

export NOVA_STATE_DIR=$(mktemp -d)
trap 'rm -rf "$NOVA_STATE_DIR"' EXIT

gcc -O1 -Wall -Wextra -I tools/ui-kit -o /tmp/nv_clipos_test \
	tools/ui-kit/test-clipos-host.c tools/ui-kit/nova-clip-os.c \
	tools/ui-kit/nova-clip-history.c tools/ui-kit/nova-copypaste.c \
	tools/ui-kit/nova-clipboard.c tools/ui-kit/nova-sel.c

/tmp/nv_clipos_test
