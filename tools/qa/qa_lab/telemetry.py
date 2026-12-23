"""Telemetry collector.

Samples the device before, during and after a run: boot counters, load, memory,
thermal zones, battery and GPU state. Each sample is stored with the run so a
report can show the environment a result was produced in, and so a long soak can
be plotted.
"""
from __future__ import annotations

import time
from typing import Any

from .device import Device
from .qtp import QtpError

PROC_KEYS = ("MemTotal", "MemFree", "MemAvailable", "SwapTotal", "SwapFree")


def snapshot(device: Device) -> dict[str, Any]:
    sample: dict[str, Any] = {"taken": time.strftime("%Y-%m-%dT%H:%M:%S%z")}
    try:
        status = device.status()
        sample["status"] = {key: status[key] for key in sorted(status)}
    except QtpError as exc:
        sample["status_error"] = str(exc)
    try:
        uptime = device.probe("read up r < /proc/uptime; printf '%s\\n' \"$up\"").stdout.strip()
        sample["uptime_s"] = float(uptime) if uptime else None
    except (QtpError, ValueError):
        sample["uptime_s"] = None
    try:
        load = device.probe("read a b c r < /proc/loadavg; printf '%s %s %s %s\\n' \"$a\" \"$b\" \"$c\" \"$r\"")
        sample["loadavg"] = load.stdout.strip()
    except QtpError:
        sample["loadavg"] = None
    try:
        mem = device.probe(
            "while IFS= read -r line; do case \"$line\" in Mem*|Swap*) printf '%s\\n' \"$line\";; esac; done < /proc/meminfo"
        )
        values: dict[str, int] = {}
        for line in mem.lines():
            key, _, rest = line.partition(":")
            field = rest.split()
            if field and field[0].isdigit():
                values[key] = int(field[0])
        sample["meminfo_kb"] = values
    except QtpError as exc:
        sample["meminfo_error"] = str(exc)
    try:
        sample["thermal"] = {
            "nova_hw": device.section("thermal"),
        }
    except QtpError as exc:
        sample["thermal_error"] = str(exc)
    return sample


class Soak:
    """Repeated sampling with a stop condition, used by the stability suite."""

    def __init__(self, device: Device, seconds: float, interval: float = 10.0):
        self.device = device
        self.seconds = seconds
        self.interval = interval
        self.samples: list[dict[str, Any]] = []

    def run(self) -> list[dict[str, Any]]:
        deadline = time.monotonic() + self.seconds
        while time.monotonic() < deadline:
            self.samples.append(snapshot(self.device))
            time.sleep(self.interval)
        return self.samples

    def rebooted(self) -> bool:
        uptimes = [sample.get("uptime_s") for sample in self.samples
                   if sample.get("uptime_s") is not None]
        return any(later < earlier for earlier, later in zip(uptimes, uptimes[1:]))

    def memory_growth_pct(self) -> float | None:
        values = [sample.get("meminfo_kb", {}).get("MemAvailable")
                  for sample in self.samples]
        values = [value for value in values if value]
        if len(values) < 2 or values[0] == 0:
            return None
        return round((values[-1] - values[0]) * 100.0 / values[0], 2)
