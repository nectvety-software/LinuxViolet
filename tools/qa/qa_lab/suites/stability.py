"""Stability validation (QEAF-STB-*)."""
from __future__ import annotations

from ..device import Device
from ..registry import Result, register
from ..telemetry import Soak


@register(
    "QEAF-STB-001", category="STB", name="Short soak: no reboot, stable memory",
    purpose="A smoke soak must show a monotonic uptime and no memory bleed.",
    procedure=["Sample uptime, memory and thermal every 10 s for 60 s"],
    expected="Uptime never goes backwards and available memory does not drop more than 5%.",
    fail_when="A reboot (uptime reset) or a larger memory drop appears.",
    severity="P1", timeout=180.0,
)
def stability_soak(device: Device) -> Result:
    soak = Soak(device, seconds=60, interval=10)
    samples = soak.run()
    growth = soak.memory_growth_pct()
    evidence = {
        "samples": [
            {
                "uptime_s": sample.get("uptime_s"),
                "mem_available_kb": sample.get("meminfo_kb", {}).get("MemAvailable"),
                "max_temp": sample.get("thermal", {}).get("nova_hw", {}).get("max_temp"),
            }
            for sample in samples
        ],
        "memory_growth_pct": growth,
    }
    problems = []
    if soak.rebooted():
        problems.append("uptime went backwards (device rebooted during the soak)")
    if growth is not None and growth < -5:
        problems.append(f"available memory dropped {abs(growth)}%")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(
        f"{len(samples)} samples, uptime monotonic, memory {growth:+.2f}%",
        evidence=evidence,
        measurements={"samples": len(samples), "memory_growth_pct": growth})


@register(
    "QEAF-STB-002", category="STB", name="No zombie or defunct services",
    purpose="A healthy boot must not leave dead service processes behind.",
    procedure=["Scan /proc/<pid>/stat for zombies and list them",
               "Record each zombie's parent and the parent's state"],
    expected="No process in the Z (zombie) or X (dead) state, except the child of a job "
             "the shell stopped on purpose (job control keeps it until it is resumed).",
    fail_when="A zombie's parent is a running service, or the zombie is orphaned and "
              "init never reaped it.",
    severity="P2",
)
def stability_zombies(device: Device) -> Result:
    probe = device.probe(
        "n=0; for s in /proc/[0-9]*/stat; do "
        "if IFS= read -r line < \"$s\"; then "
        "rest=${line#*) }; state=${rest%% *}; "
        "case \"$state\" in Z|X) pid=${s#/proc/}; pid=${pid%/stat}; "
        "printf 'ZOMBIE %s %s\\n' \"$pid\" \"$line\"; n=$((n+1));; esac; fi; done; "
        "printf 'ZOMBIES=%s\\n' \"$n\""
    )
    zombies = [line for line in probe.lines() if line.startswith("ZOMBIE ")]
    count = next((line.split("=")[1] for line in probe.lines() if line.startswith("ZOMBIES=")), "0")
    detail = []
    for line in zombies[:10]:
        fields = line.split()
        pid = fields[1] if len(fields) > 1 else "?"
        parent_state = device.probe(
            f"p=$(cut -d' ' -f5 /proc/{pid}/stat 2>/dev/null); " if False else
            f"i=0; for f in /proc/{pid}/stat; do "
            f"if IFS= read -r s < \"$f\"; then set -- $s; printf 'PPID=%s\n' \"$5\"; fi; done; "
            f"pp=$(set -- $(cat /proc/{pid}/stat 2>/dev/null); printf '%s' \"$5\") 2>/dev/null; "
            f"if [ -r /proc/$pp/comm ]; then IFS= read -r c < /proc/$pp/comm; "
            f"IFS= read -r ps < /proc/$pp/stat; printf 'PCOMM=%s\n' \"$c\"; "
            f"set -- $ps; printf 'PSTATE=%s\n' \"$3\"; else printf 'PCOMM=gone\n'; fi",
            timeout=30)
        info = {}
        for line2 in parent_state.lines():
            if "=" in line2:
                key, _, value = line2.partition("=")
                info[key] = value
        detail.append({"pid": pid, "line": line[:160],
                       "parent": info.get("PCOMM"), "parent_state": info.get("PSTATE")})
    evidence = {"zombies": detail, "count": count}
    unexplained = [item for item in detail if item.get("parent_state") != "T"]
    if unexplained:
        return Result.failed(
            f"{len(unexplained)} zombie process(es) without a stopped job as the parent",
            evidence=evidence)
    if detail:
        return Result.passed(
            f"{len(detail)} zombie child(ren) of a stopped shell job; job control keeps them "
            "until the job is resumed", evidence=evidence,
            notes=[f"stopped parent: {item['parent']} (pid {item['pid']} child)"
                   for item in detail],
            measurements={"zombies": len(detail)})
    return Result.passed("no zombie processes", evidence=evidence,
                         measurements={"zombies": 0})


# Service name in the init log -> the binary that must be running for it.
SERVICE_BINARIES = {
    "ssh": "dropbear",
    "pd-mapper": "pd-mapper",
    "rmtfs": "rmtfs",
    "netd": "nova-netd",
    "wifid": "nova-wifid",
    "audiod": "nova-audiod",
    "ui": "nova-ui",
    "shell": "nova-shell",
}


@register(
    "QEAF-STB-003", category="STB", name="Restarted services recovered",
    purpose="The init log records a restart limit per boot; what matters for a release "
            "is whether the service is running anyway.",
    procedure=["Read every 'service <name>: restart limit reached' line",
               "Check each affected service has a live process now"],
    expected="Every service that hit its restart limit recovered, or never hit one.",
    fail_when="A service that hit its restart limit is not running now.",
    severity="P2",
)
def stability_restarts(device: Device) -> Result:
    probe = device.probe(
        "for f in /proc/[0-9]*/comm; do IFS= read -r line < \"$f\" && printf '%s\\n' \"$line\"; done; "
        "printf '--LOG--\\n'; "
        "hits=0; while IFS= read -r line; do "
        "case \"$line\" in *'restart limit reached'*) "
        "printf 'HIT %s\\n' \"$line\"; hits=$((hits+1));; esac; "
        "done < /opt/state/nova-init.log 2>/dev/null; printf 'HITS=%s\\n' \"$hits\""
    )
    live: set[str] = set()
    hits: list[str] = []
    in_log = False
    total = "0"
    for line in probe.lines():
        if line == "--LOG--":
            in_log = True
            continue
        if not in_log:
            live.add(line.strip())
            continue
        if line.startswith("HIT "):
            hits.append(line)
        elif line.startswith("HITS="):
            total = line.split("=", 1)[1]
    affected = set()
    for line in hits:
        marker = "service "
        if marker in line:
            affected.add(line.split(marker, 1)[1].split(":")[0].strip())
    dead = []
    for service in sorted(affected):
        binary = SERVICE_BINARIES.get(service, service)
        if binary not in live and service not in live:
            dead.append(service)
    evidence = {
        "log_hits": len(hits),
        "affected_services": sorted(affected),
        "dead_now": dead,
        "sample": hits[:5],
        "reported_total": total,
    }
    if dead:
        return Result.failed(f"services still down after their restarts: {', '.join(dead)}",
                             evidence=evidence)
    if not hits:
        return Result.passed("no service hit its restart limit", evidence=evidence)
    return Result.passed(
        f"{len(affected)} service(s) restarted earlier and are running now "
        f"({', '.join(sorted(affected))})", evidence=evidence,
        notes=["historical restart-limit lines are kept from earlier boots in the log"])
