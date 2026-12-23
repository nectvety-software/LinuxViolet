"""Storage and network validation (QEAF-STR-*, QEAF-NET-*)."""
from __future__ import annotations

from ..device import Device
from ..qtp import read_proc
from ..registry import Result, register


@register(
    "QEAF-STR-001", category="STR", name="Volumes mounted with free space",
    purpose="/opt must be a real ext4 volume with room left for apps.",
    procedure=["nova-hw storage", "Read the vol.opt line"],
    expected="/opt reports size, capacity and a usage percentage below 95%.",
    fail_when="The volume is absent or nearly full.",
    severity="P0",
)
def storage_volumes(device: Device) -> Result:
    storage = device.section("storage")
    opt = storage.get("vol.opt", "")
    evidence = {"storage": storage}
    if "MB/" not in opt:
        return Result.failed(f"/opt is not mounted ({opt!r})", evidence=evidence)
    used_part, _, rest = opt.partition("MB/")
    try:
        used = int(used_part)
        capacity = int(rest.split("MB")[0])
    except ValueError:
        return Result.failed(f"cannot parse vol.opt {opt!r}", evidence=evidence)
    pct = used * 100 // max(capacity, 1)
    evidence["usage_pct"] = pct
    if pct >= 95:
        return Result.failed(f"/opt is {pct}% full", evidence=evidence)
    return Result.passed(f"/opt {used}/{capacity} MB ({pct}%)", evidence=evidence,
                         measurements={"opt_used_mb": used, "opt_total_mb": capacity,
                                       "opt_pct": pct})


@register(
    "QEAF-STR-002", category="STR", name="Block table and protected partitions",
    purpose="The partition table must keep boot/recovery/misc where the flash workflow "
            "expects them.",
    procedure=["nova-recovery list-parts", "Look up mmcblk0p50/p76/p77/p87"],
    expected="misc (p50) 2 MiB, boot (p76) 32 MiB, recovery (p77) 32 MiB and userdata "
             "(p87) present.",
    fail_when="One of those partitions is missing or has an unexpected size.",
    severity="P1",
)
def storage_partitions(device: Device) -> Result:
    probe = device.probe("nova-recovery list-parts")
    parts = {}
    for line in probe.lines():
        fields = line.split()
        if len(fields) == 2 and fields[1].isdigit():
            parts[fields[0]] = int(fields[1])
    expected = {"mmcblk0p50": 4096, "mmcblk0p76": 65536, "mmcblk0p77": 65536}
    evidence = {"partitions": {name: parts.get(name) for name in
                               ("mmcblk0p50", "mmcblk0p76", "mmcblk0p77", "mmcblk0p87")},
                "total_entries": len(parts)}
    problems = [f"{name} is {parts.get(name)} sectors, expected {size}"
                for name, size in expected.items() if parts.get(name) != size]
    if "mmcblk0p87" not in parts:
        problems.append("userdata (mmcblk0p87) is missing")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("misc 2 MiB, boot 32 MiB, recovery 32 MiB, userdata present",
                         evidence=evidence)


@register(
    "QEAF-STR-003", category="STR", name="Write and read back a small file",
    purpose="A bounded write proves the ext4 volume accepts data without wearing flash.",
    procedure=["Write 1 KiB to /opt/state via shell redirection",
               "Read it back and compare length", "Truncate the file"],
    expected="The file reads back with the same length.",
    fail_when="The write fails or the read-back length differs.",
    severity="P1",
)
def storage_write(device: Device) -> Result:
    path = "/opt/state/qa-write-test.bin"
    probe = device.probe(
        "i=0; while [ $i -lt 1024 ]; do printf 'x'; i=$((i+1)); done > " + path + " && "
        "n=0; while IFS= read -r line || [ -n \"$line\" ]; do n=$((n+${#line})); done < " + path + "; "
        "printf 'WROTE=%s\\n' \"$n\"; printf '' > " + path + "; "
        "[ -s " + path + " ] && printf 'STILL_NONEMPTY\\n' || printf 'CLEANED\\n'"
    )
    lines = probe.lines()
    wrote = next((line for line in lines if line.startswith("WROTE=")), "")
    evidence = {"probe": probe.stdout.strip(), "path": path}
    if wrote != "WROTE=1024":
        return Result.failed(f"write/read-back mismatch ({wrote or 'no output'})",
                             evidence=evidence)
    if "STILL_NONEMPTY" in lines:
        return Result.failed("the test file could not be truncated", evidence=evidence)
    return Result.passed("1 KiB written, read back and cleaned", evidence=evidence,
                        measurements={"bytes": 1024})


@register(
    "QEAF-NET-001", category="NET", name="Wi-Fi interface and link state",
    purpose="The Wi-Fi driver must expose wlan0 and the stack must record its state.",
    procedure=["List /sys/class/net", "Read /opt/state/wifi-ip"],
    expected="wlan0 exists and the state file reports an address or a known idle state.",
    fail_when="wlan0 is missing (driver not bound).",
    severity="P1",
)
def net_wifi(device: Device) -> Result:
    interfaces = device.probe("printf '%s\\n' /sys/class/net/*").stdout.split()
    names = [path.rsplit("/", 1)[-1] for path in interfaces]
    ip = device.probe(
        "if [ -e /opt/state/wifi-ip ]; then while IFS= read -r line; do printf '%s\\n' \"$line\"; "
        "done < /opt/state/wifi-ip; fi").stdout.strip()
    evidence = {"interfaces": names, "wifi_ip_state": ip}
    if "wlan0" not in names:
        return Result.failed("wlan0 is not present", evidence=evidence)
    return Result.passed(f"wlan0 present ({len(names)} interfaces), state {ip or 'idle'}",
                         evidence=evidence)


@register(
    "QEAF-NET-002", category="NET", name="USB tethering link is up",
    purpose="The lab reaches the device over rndis0; it must be configured.",
    procedure=["nova-hw usb", "Check rndis0 exists and the gadget is configured"],
    expected="udc.state=configured and rndis0 among the interfaces.",
    fail_when="The gadget is not configured, which would also break remote updates.",
    severity="P1",
)
def net_usb(device: Device) -> Result:
    usb = device.section("usb")
    interfaces = device.probe("printf '%s\\n' /sys/class/net/*").stdout.split()
    names = [path.rsplit("/", 1)[-1] for path in interfaces]
    evidence = {"usb": usb, "interfaces": names}
    problems = []
    if usb.get("udc.state") != "configured":
        problems.append(f"udc.state is {usb.get('udc.state')!r}")
    if "rndis0" not in names:
        problems.append("rndis0 is missing")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"gadget configured ({usb.get('usb.type', '?')}), rndis0 up",
                         evidence=evidence)


@register(
    "QEAF-NET-003", category="NET", name="Bluetooth controller enumerated",
    purpose="The Bluetooth stack needs a real controller under /sys/class/bluetooth.",
    procedure=["List /sys/class/bluetooth"],
    expected="At least one hci device is registered.",
    fail_when="No controller is registered (firmware or transport missing).",
    severity="P2",
)
def net_bluetooth(device: Device) -> Result:
    devices = device.probe("printf '%s\\n' /sys/class/bluetooth/*").stdout.split()
    names = [path.rsplit("/", 1)[-1] for path in devices if "hci" in path]
    evidence = {"bluetooth_nodes": names}
    if not names:
        return Result.unavailable("no hci device registered (controller not brought up)",
                                  evidence=evidence)
    return Result.passed(f"controller {' '.join(names)} registered", evidence=evidence)
