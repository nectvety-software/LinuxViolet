#!/bin/bash
# Fetch Alpine e2fsprogs (aarch64, musl) and pack mkfs.ext4 + libs as a tarball
set -euo pipefail
BASE=https://dl-cdn.alpinelinux.org/alpine/latest-stable/main/aarch64
DL=/root/build/dl-e2fs
STAGE=/root/build/e2fs-stage
OUT=/mnt/d/os-system/LinuxViolet/out
mkdir -p "$DL" "$STAGE"
cd "$DL"

curl -s "$BASE/APKINDEX.tar.gz" -o APKINDEX.tar.gz
tar -xzf APKINDEX.tar.gz -O APKINDEX > /tmp/apkindex

pick() { # package name -> apk filename + deps
	python3 - "$1" <<'PY'
import sys, re
pkg = sys.argv[1]
recs = open('/tmp/apkindex').read().split('\n\n')
for r in recs:
    d = {}
    for line in r.splitlines():
        if len(line) > 2 and line[1] == ':':
            d[line[0]] = line[2:]
    if d.get('P') == pkg:
        print(d.get('V', ''))
        print(d.get('D', ''))
        break
PY
}

# resolve dependency closure (only libs we care about)
get_pkg() {
	local name=$1
	local ver deps
	ver=$(pick "$name" | sed -n 1p)
	deps=$(pick "$name" | sed -n 2p)
	[ -n "$ver" ] || { echo "missing package $name"; return 1; }
	local f="${name}-${ver}.apk"
	[ -f "$f" ] || curl -sfLO "$BASE/$f"
	echo "$f"
	for d in $deps; do
		case "$d" in
			so:*|!*) : ;;
			*) : ;;
		esac
	done
}

# e2fsprogs needs: e2fsprogs-libs, libblkid, libuuid (musl/ld-musl already in rootfs)
PKGS=""
for p in e2fsprogs e2fsprogs-libs libcom_err libblkid libuuid libeconf; do
	PKGS="$PKGS $(get_pkg $p)"
done
echo "packages:$PKGS"

rm -rf "$STAGE"; mkdir -p "$STAGE"
for a in $PKGS; do
	tar -xzf "$a" -C "$STAGE" 2>/dev/null || true
done
rm -f "$STAGE"/.PKGINFO "$STAGE"/.SIGN.* "$STAGE"/.post-install "$STAGE"/.pre-deinstall 2>/dev/null || true

# keep only mkfs/fsck tools + libs
( cd "$STAGE"
  mkdir -p keep/sbin keep/usr/sbin keep/usr/lib keep/lib
  for b in sbin/mkfs.ext2 sbin/mkfs.ext3 sbin/mkfs.ext4 sbin/mke2fs sbin/e2fsck sbin/fsck.ext4; do
	[ -e "$b" ] && cp -a "$b" keep/sbin/
  done
  for l in usr/lib/*.so*; do
	[ -e "$l" ] && cp -a "$l" keep/usr/lib/ 2>/dev/null || true
  done
  rm -rf keep/lib
)
cd "$STAGE/keep"
tar -czf "$OUT/e2fs-tools.tar.gz" .
ls -la "$OUT/e2fs-tools.tar.gz"
tar -tzf "$OUT/e2fs-tools.tar.gz" | head -20
