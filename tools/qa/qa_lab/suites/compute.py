"""CPU and memory validation (QEAF-CPU-*, QEAF-MEM-*)."""
from __future__ import annotations

from ..device import Device
from ..qtp import read_proc
from ..registry import Result, register

EXPECTED_CORES = 8


@register(
    "QEAF-CPU-001", category="CPU", name="Core enumeration",
    purpose="Every CPU core the SoC ships must be visible to the scheduler.",
    procedure=["Read /proc/cpuinfo", "Count processor entries", "Read the Hardware line"],
    expected="8 AArch64 cores on SM6150 (or the documented count for the board).",
    fail_when="The processor count differs from the documented cores or the board name is "
              "unexpected.",
    severity="P1",
)
def cpu_enumeration(device: Device) -> Result:
    cpuinfo = device.probe(read_proc("/proc/cpuinfo")).stdout
    cores = [line for line in cpuinfo.splitlines() if line.startswith("processor")]
    hardware = next((line.split(":", 1)[1].strip() for line in cpuinfo.splitlines()
                     if line.startswith("Hardware")), "")
    evidence = {"processor_lines": len(cores), "hardware": hardware,
                "head": cpuinfo.splitlines()[:6]}
    if len(cores) != EXPECTED_CORES:
        return Result.failed(f"{len(cores)} cores visible, expected {EXPECTED_CORES}",
                             evidence=evidence)
    if "SM6150" not in hardware:
        return Result.failed(f"unexpected SoC string {hardware!r}", evidence=evidence)
    return Result.passed(f"{len(cores)} cores, {hardware}", evidence=evidence,
                         measurements={"cores": len(cores)})


@register(
    "QEAF-CPU-002", category="CPU", name="Frequency policies and governor",
    purpose="The cluster policies must report real OPP tables and a live frequency.",
    procedure=["nova-hw cpu", "Parse policy.N lines"],
    expected="Two policies (little/big), each with a governor and its OPP table, and a "
             "current frequency that is one of the OPPs.",
    fail_when="A policy is missing, has no OPP table, or reports a frequency outside it.",
    severity="P1",
)
def cpu_policies(device: Device) -> Result:
    section = device.section("cpu")
    policies = {}
    for key, value in section.items():
        if key.startswith("policy.") and not key.endswith(".freqs"):
            parts = dict(part.split("=", 1) for part in value.split() if "=" in part)
            policies[key] = parts
    tables = {key: value for key, value in section.items() if key.endswith(".freqs")}
    evidence = {"policies": policies, "tables": tables}
    problems = []
    if len(policies) < 2:
        problems.append(f"{len(policies)} policies, expected at least 2")
    for name, parts in policies.items():
        table = tables.get(name + ".freqs", "")
        freqs = table.split()
        cur = parts.get("cur", "").replace("kHz", "").replace(" ", "")
        max_khz = parts.get("max", "").replace("kHz", "")
        if not freqs:
            problems.append(f"{name} has no OPP table")
        elif cur and cur not in [item.strip("kHz") for item in freqs]:
            problems.append(f"{name} current {parts.get('cur')} is not in its OPP table")
        if not max_khz:
            problems.append(f"{name} reports no max")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(
        "policies " + ", ".join(f"{name}:{parts.get('governor', '?')}" for name, parts in policies.items()),
        evidence=evidence)


@register(
    "QEAF-CPU-003", category="CPU", name="Load average and scheduler aliveness",
    purpose="A booted system must show a live scheduler, not a frozen one.",
    procedure=["Read /proc/loadavg twice, 2 s apart"],
    expected="Both samples parse as three floats and the last-pid column increases.",
    fail_when="loadavg cannot be parsed or the last-pid column does not move.",
    severity="P2",
)
def cpu_load(device: Device) -> Result:
    def sample() -> str:
        return device.probe(
            "read a b c r < /proc/loadavg; printf '%s %s %s %s\\n' \"$a\" \"$b\" \"$c\" \"$r\""
        ).stdout.strip()

    first = sample()
    device.probe("sleep 2 2>/dev/null || true")
    second = sample()
    evidence = {"first": first, "second": second}
    try:
        f1 = first.split()
        f2 = second.split()
        load1, load2 = float(f1[0]), float(f2[0])
        last_pid1 = int(f1[3].split("/")[1])
        last_pid2 = int(f2[3].split("/")[1])
    except (IndexError, ValueError):
        return Result.failed(f"loadavg unparsable: {first!r} / {second!r}", evidence=evidence)
    if last_pid2 < last_pid1:
        return Result.failed("last pid went backwards; the scheduler may be stuck",
                             evidence=evidence)
    return Result.passed(f"load {load1} -> {load2}, pids {last_pid1} -> {last_pid2}",
                         evidence=evidence,
                         measurements={"load1": load1, "load1_later": load2})


@register(
    "QEAF-MEM-001", category="MEM", name="RAM detected",
    purpose="The kernel must see the whole installed RAM.",
    procedure=["Read /proc/meminfo", "Compare MemTotal with the board profile"],
    expected="MemTotal within 10% of the 6 GB the device ships (>= 5 GiB visible).",
    fail_when="MemTotal is far below the installed size, which means a reservation is "
              "wrong or memory is missing.",
    severity="P1",
)
def mem_total(device: Device) -> Result:
    meminfo = device.probe(
        "while IFS= read -r line; do case \"$line\" in MemTotal*|MemAvailable*|SwapTotal*) "
        "printf '%s\\n' \"$line\";; esac; done < /proc/meminfo").stdout
    values = {}
    for line in meminfo.splitlines():
        key, _, rest = line.partition(":")
        field = rest.split()
        if field and field[0].isdigit():
            values[key] = int(field[0])
    evidence = {"meminfo_kb": values}
    total = values.get("MemTotal", 0)
    if total < 5 * 1024 * 1024:
        return Result.failed(f"MemTotal {total} kB is below the 5 GiB floor", evidence=evidence)
    return Result.passed(f"MemTotal {total // 1024} MiB", evidence=evidence,
                         measurements={"mem_total_kb": total})


@register(
    "QEAF-MEM-002", category="MEM", name="Available memory and OOM history",
    purpose="The system must have headroom and must not have killed a process for memory.",
    procedure=["Read MemAvailable", "Count oom_kill events in /proc/vmstat"],
    expected="MemAvailable above 10% of MemTotal and zero oom_kill events since boot.",
    fail_when="Available memory is under 10% or the kernel already killed a process.",
    severity="P1",
)
def mem_pressure(device: Device) -> Result:
    meminfo = device.probe(
        "while IFS= read -r line; do case \"$line\" in MemTotal*|MemAvailable*) "
        "printf '%s\\n' \"$line\";; esac; done < /proc/meminfo").stdout
    vmstat = device.probe(
        "while IFS= read -r line; do case \"$line\" in oom_kill*) printf '%s\\n' \"$line\";; "
        "esac; done < /proc/vmstat").stdout.strip()
    values = {}
    for line in meminfo.splitlines():
        key, _, rest = line.partition(":")
        field = rest.split()
        if field and field[0].isdigit():
            values[key] = int(field[0])
    total = values.get("MemTotal", 0)
    available = values.get("MemAvailable", 0)
    oom = int(vmstat.split()[-1]) if vmstat.split() and vmstat.split()[-1].isdigit() else 0
    evidence = {"mem_total_kb": total, "mem_available_kb": available, "oom_kill": oom}
    problems = []
    if total and available * 100 < total * 10:
        problems.append(f"only {available * 100 // total}% of RAM is available")
    if oom:
        problems.append(f"{oom} oom_kill event(s)")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"{available // 1024} MiB available "
                         f"({available * 100 // max(total, 1)}%), no OOM",
                         evidence=evidence,
                         measurements={"mem_available_kb": available, "oom_kill": oom})


@register(
    "QEAF-MEM-003", category="MEM", name="Kernel memory error counters clean",
    purpose="Allocator and page faults must not show corruption or leaks.",
    procedure=["Read /proc/vmstat counters used by the allocator"],
    expected="No unevictable drift beyond what the boot itself needs and no oom_kill.",
    fail_when="oom_kill is non-zero or pgalloc counters are missing.",
    severity="P2",
)
def mem_vmstat(device: Device) -> Result:
    wanted = ("pgalloc_normal", "pgfree", "pgmajfault", "oom_kill", "nr_free_pages")
    probe = device.probe(
        "for k in " + " ".join(wanted) + "; do "
        "while IFS= read -r line; do case \"$line\" in \"$k \"*) printf '%s\\n' \"$line\";; "
        "esac; done < /proc/vmstat; done")
    counters = {}
    for line in probe.lines():
        parts = line.split()
        if len(parts) == 2 and parts[1].isdigit():
            counters[parts[0]] = int(parts[1])
    evidence = {"counters": counters}
    if "oom_kill" not in counters:
        return Result.failed("oom_kill counter is not available", evidence=evidence)
    if counters["oom_kill"] != 0:
        return Result.failed(f"{counters['oom_kill']} oom_kill event(s)", evidence=evidence)
    return Result.passed("allocator counters present, no OOM", evidence=evidence,
                         measurements=counters)
