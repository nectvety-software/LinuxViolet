#!/bin/bash
# Host test for rootfs-overlay/usr/bin/qeaf-preload (run from repo root).
set -u
cd "$(dirname "$0")/../.."
SCRIPT="$PWD/rootfs-overlay/usr/bin/qeaf-preload"
T="$PWD/tmp/preload-test"
rm -rf "$T/root" "$T/bin"
mkdir -p "$T/root/preload" "$T/root/apps" "$T/root/state" "$T/bin"

# stub installer: mimics qeaf-install for the preload logic
cat > "$T/bin/fake-install" <<'EOF'
#!/bin/sh
pkg="$1"
mf=$(unzip -p "$pkg" manifest.json 2>/dev/null)
id=$(printf '%s\n' "$mf" | sed -n 's/^[[:space:]]*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -1)
ver=$(printf '%s\n' "$mf" | sed -n 's/^[[:space:]]*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -1)
echo "STUB installer=${QEAF_INSTALLER:-} pkg=$(basename "$pkg") id=$id ver=$ver" >> "$STUB_LOG"
if [ "${STUB_FAIL:-}" = "1" ]; then
    echo "ERROR VERIFY_FAILED stub failure"
    exit 1
fi
mkdir -p "$QEAF_APPS_DIR/$id"
{
    printf 'id=%s\nversion=%s\ninstaller=%s\n' "$id" "$ver" "${QEAF_INSTALLER:-cli}"
    if [ "${QEAF_INSTALLER:-cli}" = "preload" ]; then printf 'system=1\n'; fi
} > "$QEAF_APPS_DIR/$id/.qeaf-install"
echo "INSTALL-OK $id"
EOF
chmod +x "$T/bin/fake-install"

# test packages: generated with python zipfile (manifest layout of the packager)
python - "$T/root/preload" <<'PY'
import json, sys, zipfile, os
out = sys.argv[1]
def make(name, app_id, version, manifest=True):
    p = os.path.join(out, name)
    with zipfile.ZipFile(p, "w") as z:
        if manifest:
            z.writestr("manifest.json", json.dumps({
                "format": "qeapp", "format_version": 2, "abi_version": 9,
                "id": app_id, "name": "Test App " + version,
                "version": version, "architecture": ["arm64"]}, indent=2))
        z.writestr("payload.bin", b"x" * 64)
make("app-1.2.0.qeapp", "org.test.app", "1.2.0")
make("other-0.1.0.qeapp", "org.test.other", "0.1.0")
make("bad.qeapp", "", "", manifest=False)
PY

run() {
    env QEAF_PRELOAD_DIR="$T/root/preload" \
        QEAF_APPS_DIR="$T/root/apps" \
        QEAF_PRELOAD_STATE="$T/root/state/preload" \
        QEAF_INSTALL_BIN="$T/bin/fake-install" \
        QEAF_MOUNTS_FILE="$T/mounts" \
        STUB_LOG="$T/stub.log" \
        STUB_FAIL="${STUB_FAIL:-0}" \
        bash "$SCRIPT"
}

echo "== 1. /opt not mounted -> skip =="
printf 'proc /proc proc rw 0 0\n' > "$T/mounts"
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] && echo "$out" | grep -q 'not mounted' && [ ! -s "$T/stub.log" ] && echo "PASS 1" || echo "FAIL 1"

echo "== 2. fresh boot -> install app + other, skip bad =="
printf 'proc /proc proc rw 0 0\n/dev/mmcblk0p87 /opt ext4 rw 0 0\n' > "$T/mounts"
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] && [ "$(grep -c 'STUB installer=preload' "$T/stub.log")" = "2" ] \
  && grep -q '^system=1$' "$T/root/apps/org.test.app/.qeaf-install" \
  && grep -q '^system=1$' "$T/root/apps/org.test.other/.qeaf-install" \
  && [ -f "$T/root/state/preload/org.test.app" ] && [ -s "$T/root/state/preload/org.test.other" ] \
  && echo "PASS 2" || echo "FAIL 2"

echo "== 3. same versions -> skip, installer not called =="
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] && [ ! -s "$T/stub.log" ] && echo "$out" | grep -q 'already installed' && echo "PASS 3" || echo "FAIL 3"

echo "== 4. installed older (0.9.0) -> update from image =="
sed -i 's/^version=.*/version=0.9.0/' "$T/root/apps/org.test.app/.qeaf-install"
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
grep -q 'STUB .* id=org.test.app ver=1.2.0' "$T/stub.log" && grep -q '^version=1.2.0$' "$T/root/apps/org.test.app/.qeaf-install" \
  && grep -q '^system=1$' "$T/root/apps/org.test.app/.qeaf-install" && echo "PASS 4" || echo "FAIL 4"

echo "== 5. installed newer (1.5.0) -> keep user update, marker refreshed, system=1 added =="
sed -i 's/^version=.*/version=1.5.0/' "$T/root/apps/org.test.app/.qeaf-install"
sed -i '/^system=1$/d; s/^installer=.*/installer=cli/' "$T/root/apps/org.test.app/.qeaf-install"
rm -f "$T/root/state/preload/org.test.app"
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
[ ! -s "$T/stub.log" ] && echo "$out" | grep -q 'org.test.app 1.5.0 kept' \
  && [ -f "$T/root/state/preload/org.test.app" ] && grep -q '^version=1.5.0$' "$T/root/apps/org.test.app/.qeaf-install" \
  && grep -q '^system=1$' "$T/root/apps/org.test.app/.qeaf-install" \
  && echo "PASS 5" || echo "FAIL 5"

echo "== 6. installer failure -> logged, no marker, script still exits 0 =="
rm -rf "$T/root/apps/org.test.app" "$T/root/state/preload/org.test.app"
: > "$T/stub.log"
out=$(STUB_FAIL=1 run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] && echo "$out" | grep -q 'FAILED (rc=1)' && [ ! -e "$T/root/state/preload/org.test.app" ] \
  && echo "PASS 6" || echo "FAIL 6"

echo "== 7. folder without metadata -> reinstall + stale marker dropped =="
mkdir -p "$T/root/apps/org.test.app" "$T/root/state/preload"
echo "stale" > "$T/root/state/preload/org.test.gone"
: > "$T/stub.log"
out=$(STUB_FAIL=0 run); rc=$?
echo "$out" | sed 's/^/   /'
grep -q 'STUB .* id=org.test.app ver=1.2.0' "$T/stub.log" \
  && [ ! -e "$T/root/state/preload/org.test.gone" ] && echo "$out" | grep -q 'unmarked org.test.gone' \
  && echo "PASS 7" || echo "FAIL 7"

echo "== 8. missing preload dir -> silent exit 0 =="
out=$(env QEAF_PRELOAD_DIR="$T/nope" QEAF_APPS_DIR="$T/root/apps" QEAF_PRELOAD_STATE="$T/root/state/preload" \
    QEAF_INSTALL_BIN="$T/bin/fake-install" QEAF_MOUNTS_FILE="$T/mounts" STUB_LOG="$T/stub.log" bash "$SCRIPT"); rc=$?
[ $rc -eq 0 ] && [ -z "$out" ] && echo "PASS 8" || { echo "FAIL 8: $out"; }

echo "== 9. same version but legacy metadata (no system=1) -> refresh from image =="
# state after test 7: org.test.app 1.2.0 installed by preload; simulate a
# manual/portable install with the same version but no system metadata.
sed -i '/^system=1$/d; s/^installer=.*/installer=files/' "$T/root/apps/org.test.app/.qeaf-install"
: > "$T/stub.log"
out=$(STUB_FAIL=0 run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] \
  && echo "$out" | grep -q 'org.test.app 1.2.0 missing system metadata, refreshing' \
  && grep -q 'STUB installer=preload .* id=org.test.app ver=1.2.0' "$T/stub.log" \
  && grep -q '^system=1$' "$T/root/apps/org.test.app/.qeaf-install" \
  && grep -q '^installer=preload$' "$T/root/apps/org.test.app/.qeaf-install" \
  && [ -f "$T/root/state/preload/org.test.app" ] \
  && echo "PASS 9" || echo "FAIL 9"

echo "== 10. after refresh (system=1) -> skip again, installer not called =="
: > "$T/stub.log"
out=$(run); rc=$?
echo "$out" | sed 's/^/   /'
[ $rc -eq 0 ] && [ ! -s "$T/stub.log" ] && echo "$out" | grep -q 'already installed' \
  && echo "PASS 10" || echo "FAIL 10"
