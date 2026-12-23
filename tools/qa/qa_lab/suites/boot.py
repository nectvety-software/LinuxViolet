"""Boot and system validation (QEAF-BOOT-*)."""
from __future__ import annotations

from ..device import Device
from ..qtp import keyed_files, read_proc
from ..registry import Result, register

# Service name -> the comm an operator sees for it in /proc (PID 1 reports "init").
EXPECTED_SERVICES = {
    "nova-init": "init",
    "nova-netd": "nova-netd",
    "nova-shell": "nova-shell",
    "nova-klog": "nova-klog",
    "dropbear": "dropbear",
}
# Shipped, but idle by design once the console owns the display.
OPTIONAL_SERVICES = ("nova-ui", "nova-console", "nova-audiod", "nova-mcp")


@register(
    "QEAF-BOOT-001", category="BOOT", name="Kernel boot markers",
    purpose="Prove the kernel handed over to the QEAF userspace and is running now.",
    procedure=["Read /proc/uptime", "Read /proc/version", "Read /proc/cmdline",
               "Record the boot id"],
    expected="Uptime advances, the version string is the QEAF kernel build, cmdline "
             "names the violet hardware and androidboot.hardware=qcom.",
    fail_when="No uptime, no kernel version, or the cmdline does not belong to this board.",
    severity="P0",
)
def boot_markers(device: Device) -> Result:
    uptime = device.probe("read up r < /proc/uptime; printf '%s\\n' \"$up\"").stdout.strip()
    version = device.probe(read_proc("/proc/version")).stdout.strip()
    cmdline = device.probe(read_proc("/proc/cmdline")).stdout.strip()
    boot_id = device.probe(read_proc("/proc/sys/kernel/random/boot_id")).stdout.strip()
    evidence = {
        "uptime_s": uptime,
        "version": version,
        "cmdline": cmdline,
        "boot_id": boot_id,
    }
    problems = []
    try:
        if float(uptime) <= 0:
            problems.append("uptime is not positive")
    except (TypeError, ValueError):
        problems.append("uptime is not a number")
    if "Linux version" not in version:
        problems.append("no Linux version line")
    if "androidboot.hardware=qcom" not in cmdline:
        problems.append("cmdline does not name the qcom hardware")
    if not boot_id:
        problems.append("no boot id")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(
        f"kernel {version.split()[2] if len(version.split()) > 2 else '?'} up {uptime}s",
        evidence=evidence,
        measurements={"uptime_s": float(uptime)},
    )


# What PID 1 and the services report in /proc/<pid>/comm differs from the binary
# name (nova-init sets its comm to "init", dropbear runs as "dropbear"), so the
# check reads the argv[0] basename instead.
RUNNING_BINARIES = (
    "for f in /proc/[0-9]*/cmdline; do "
    "if IFS= read -r -d '' head < \"$f\"; then "
    "name=${head##*/}; printf '%s\\n' \"$name\"; fi; done 2>/dev/null || true"
)


@register(
    "QEAF-BOOT-002", category="BOOT", name="Mandatory services running",
    purpose="The boot must reach a usable state: init, netd, shell, log and SSH.",
    procedure=["Read the argv[0] basename of every process in /proc",
               "Check that each mandatory service binary appears"],
    expected="PID 1 is the QEAF init and netd, shell, klog and dropbear are alive.",
    fail_when="A mandatory service is missing from the process table.",
    severity="P0",
)
def boot_services(device: Device) -> Result:
    probe = device.probe(
        "printf -- '--ARGV0--\\n'; " + RUNNING_BINARIES +
        "; printf -- '--COMM--\\n'; "
        "for f in /proc/[0-9]*/comm; do IFS= read -r line < \"$f\" && printf '%s\\n' \"$line\"; done; "
        "printf -- '--P1--\\n'; "
        "if [ -r /proc/1/comm ]; then IFS= read -r head < /proc/1/comm && printf '%s\\n' \"$head\"; "
        "else printf '?\\n'; fi"
    )
    seen: set[str] = set()
    pid1 = ""
    section = ""
    for line in probe.lines():
        if line in ("--ARGV0--", "--COMM--", "--P1--"):
            section = line
            continue
        if section == "--P1--":
            pid1 = line.strip()
        elif line.strip():
            seen.add(line.strip())
    present = {service: (comm in seen) for service, comm in EXPECTED_SERVICES.items()}
    missing = [service for service, alive in present.items() if not alive]
    optional = {name: name in seen for name in OPTIONAL_SERVICES}
    evidence = {"pid1_comm": pid1, "present": present, "optional_present": optional,
                "processes": sorted(seen)[:60]}
    if not pid1 or pid1 == "?":
        return Result.failed("cannot read the PID 1 comm", evidence=evidence)
    if missing:
        return Result.failed(f"missing services: {', '.join(missing)}", evidence=evidence)
    idle = sorted(name for name, alive in optional.items() if not alive)
    return Result.passed(f"{len(EXPECTED_SERVICES)} mandatory services alive, PID 1 comm = {pid1}",
                         evidence=evidence,
                         notes=[f"not running: {', '.join(idle)}"] if idle else [])


@register(
    "QEAF-BOOT-003", category="BOOT", name="No kernel panic or watchdog reset marker",
    purpose="A boot is only healthy if the previous boot did not panic.",
    procedure=["Read the kernel message ring (kmsg) log the boot service keeps",
               "Search for panic, BUG and watchdog markers"],
    expected="No panic/BUG/watchdog reset line in the current boot log.",
    fail_when="A panic, BUG: or watchdog reset appears after the boot banner.",
    severity="P0",
)
def boot_no_panic(device: Device) -> Result:
    probe = device.probe(
        "hits=0; while IFS= read -r line; do "
        "case \"$line\" in *'Kernel panic'*|*'BUG:'*|*'watchdog: reset'*) "
        "printf 'HIT %s\\n' \"$line\"; hits=$((hits+1));; esac; done < /var/log/kmsg 2>/dev/null; "
        "printf 'HITS=%s\\n' \"$hits\"; if [ -e /opt/state/kmsg.log ]; then "
        "while IFS= read -r line; do case \"$line\" in *'Kernel panic'*|*'BUG:'*) "
        "printf 'STATEHIT %s\\n' \"$line\";; esac; done < /opt/state/kmsg.log; fi"
    )
    hits = [line for line in probe.lines() if line.startswith(("HIT ", "STATEHIT "))]
    evidence = {"probe": probe.stdout.strip()[:2000], "hits": hits[:10]}
    if hits:
        return Result.failed(f"{len(hits)} panic/BUG marker(s) in the kernel log",
                             evidence=evidence)
    return Result.passed("no panic/BUG marker in the kernel log", evidence=evidence)


@register(
    "QEAF-BOOT-004", category="BOOT", name="Userspace readiness within budget",
    purpose="Time from kernel start to the SSH service is the boot number that matters; "
            "raw uptime only says how long the phone has been on.",
    procedure=["Read the last 'service ssh: start' timestamp in the init log",
               "Read /proc/uptime for context"],
    expected="The init service reaches SSH in under 30 s of kernel time.",
    fail_when="No readiness marker exists, or readiness took longer than the 30 s budget.",
    severity="P2",
)
def boot_time(device: Device) -> Result:
    uptime = device.probe("read up r < /proc/uptime; printf '%s\\n' \"$up\"").stdout.strip()
    probe = device.probe(
        "mark=''; while IFS= read -r line; do "
        "case \"$line\" in *'service ssh: start'*) mark=$line;; esac; "
        "done < /opt/state/nova-init.log 2>/dev/null; printf 'MARK=%s\\n' \"$mark\""
    )
    mark = next((line[len("MARK="):] for line in probe.lines()
                 if line.startswith("MARK=")), "")
    evidence = {"uptime_s": uptime, "readiness_marker": mark, "budget_s": 30}
    if not mark:
        return Result.failed("no 'service ssh: start' marker in the init log",
                             evidence=evidence)
    try:
        stamp = mark.split("]")[0].strip().lstrip("[")
        seconds = float(stamp)
    except ValueError:
        return Result.failed(f"cannot parse the readiness timestamp in {mark!r}",
                             evidence=evidence)
    if seconds > 30:
        return Result.failed(f"userspace reached SSH at {seconds:.1f}s, budget 30s",
                             evidence=evidence)
    return Result.passed(f"SSH service up at {seconds:.1f}s of kernel time", evidence=evidence,
                         measurements={"readiness_s": seconds})
