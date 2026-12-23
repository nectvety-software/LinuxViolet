#!/bin/sh
# Host test for the shared clipboard history sheet (model half).
#
#   bash tools/ui-kit/test-cliph-host.sh
set -e
cd "$(dirname "$0")/../.."

export NOVA_STATE_DIR=$(mktemp -d)
trap 'rm -rf "$NOVA_STATE_DIR"' EXIT

gcc -O1 -Wall -Wextra -I tools/ui-kit -o /tmp/nv_cliph_test \
	tools/ui-kit/test-cliph-host.c tools/ui-kit/nova-clip-history.c \
	tools/ui-kit/nova-clipboard.c

/tmp/nv_cliph_test
