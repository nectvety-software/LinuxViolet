# Shared helpers for the NovaLinux hardware audit scripts.
# Read-only: nothing here writes to the device, kernel or firmware.
# Sourced by the other scripts; not executable on its own.

HAVE_SHA=0
command -v sha256sum >/dev/null 2>&1 && HAVE_SHA=1

say() { printf '%s\n' "$*"; }

section() {
    printf '\n== %s ==\n' "$*"
}

# have CMD -> 0 when the command exists
have() { command -v "$1" >/dev/null 2>&1; }

# rd PATH [LABEL] -> print the first line of a sysfs/proc file if readable.
# Some power_supply attributes can block, so the read is bounded when timeout(1)
# exists (busybox has it on this device).
rd() {
    if [ -r "$1" ]; then
        if have timeout; then
            v=$(timeout 2 head -n 1 "$1" 2>/dev/null)
        else
            v=$(head -n 1 "$1" 2>/dev/null)
        fi
        printf '%s=%s\n' "${2:-$1}" "$v"
    fi
}

# run CMD... -> execute only when the command exists, never fail the audit,
# bounded to 8 s so one slow syscall cannot hang the whole report.
run() {
    if have "$1"; then
        if have timeout; then
            timeout 8 "$@" 2>&1 || true
        else
            "$@" 2>&1 || true
        fi
    else
        printf '(missing: %s)\n' "$1"
    fi
}

# hash FILE -> sha256 when available, else size only
hash() {
    if [ ! -e "$1" ]; then
        return
    fi
    if [ "$HAVE_SHA" = 1 ]; then
        sha256sum "$1" 2>/dev/null || true
    else
        printf '%s  (sha256sum unavailable)  %s bytes\n' "$1" \
            "$(wc -c <"$1" 2>/dev/null)"
    fi
}

# dmesg_grep PATTERN -> filtered dmesg when readable (ring buffer may rotate)
dmesg_grep() {
    if have dmesg && dmesg >/dev/null 2>&1; then
        dmesg 2>/dev/null | grep -iE "$1" | tail -n 40 || true
    else
        printf '(dmesg needs root; ring buffer may be rotated)\n'
    fi
}
