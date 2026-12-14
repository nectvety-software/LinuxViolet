#!/bin/sh
# Install nova-browser on the running device (RNDIS, root@192.168.42.1).
# Keeps the previous C browser as /opt/test/nova-browser.c fallback; it is
# never overwritten. Usage: DEV=root@IP scripts/deploy.sh
set -e
cd "$(dirname "$0")/.."
DEV=${DEV:-root@192.168.42.1}
BIN=target/aarch64-unknown-linux-gnu/release/nova-browser
SSH="ssh ${DEV}"
[ -n "$SSHPASS" ] && SSH="sshpass -e ssh -o StrictHostKeyChecking=no ${DEV}"

test -x "$BIN"
sha256sum "$BIN"
$SSH 'if [ ! -s /opt/test/nova-browser.c ] && [ -s /root/build/rootfs/usr/bin/nova-browser ]; then
        cp /root/build/rootfs/usr/bin/nova-browser /opt/test/nova-browser.c
      fi
      mkdir -p /opt/test
      ls -la /opt/test/nova-browser.c 2>/dev/null || true'
$SSH 'cat > /usr/bin/nova-browser.new && chmod 755 /usr/bin/nova-browser.new &&
      mv /usr/bin/nova-browser.new /usr/bin/nova-browser &&
      sha256sum /usr/bin/nova-browser' < "$BIN"
