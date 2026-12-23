"""Endurance run profiles.

A soak inside a test case proves a single window; an endurance run is a longer
profile with explicit stop conditions, so a thermal or battery limit ends the
run instead of being crossed. The result is a profile record: every sample, the
stop reason, and the verdict on what the profile was meant to show.

Safety is part of the profile, not the operator's memory: the run stops when a
thermal zone passes its limit, when the battery drops under the floor, when the
device reboots, and it never asks the device to charge harder or drain deeper.
"""
from __future__ import annotations

import re
import time
from dataclasses import dataclass, field
from typing import Any

from .device import Device
from .qtp import QtpError
from .telemetry import snapshot

DEFAULT_MAX_TEMP_C = 70.0
DEFAULT_MIN_BATTERY_PCT = 20


@dataclass
class Profile:
    minutes: float = 10.0
    interval: float = 10.0
    max_temp_c: float = DEFAULT_MAX_TEMP_C
    min_battery_pct: int = DEFAULT_MIN_BATTERY_PCT
    max_memory_growth_pct: float = 5.0

    def as_dict(self) -> dict[str, Any]:
        return {
            "minutes": self.minutes, "interval_s": self.interval,
            "max_temp_c": self.max_temp_c, "min_battery_pct": self.min_battery_pct,
            "max_memory_growth_pct": self.max_memory_growth_pct,
        }


@dataclass
class EnduranceResult:
    profile: dict[str, Any]
    samples: list[dict[str, Any]] = field(default_factory=list)
    stop_reason: str = "duration reached"
    problems: list[str] = field(default_factory=list)

    def as_dict(self) -> dict[str, Any]:
        uptimes = [sample.get("uptime_s") for sample in self.samples
                   if sample.get("uptime_s") is not None]
        temps = [sample.get("temp_c") for sample in self.samples
                 if sample.get("temp_c") is not None]
        batteries = [sample.get("battery_pct") for sample in self.samples
                     if sample.get("battery_pct") is not None]
        mem = [sample.get("mem_available_kb") for sample in self.samples
               if sample.get("mem_available_kb")]
        growth = None
        if len(mem) >= 2 and mem[0]:
            growth = round((mem[-1] - mem[0]) * 100.0 / mem[0], 2)
        return {
            "profile": self.profile,
            "verdict": "PASS" if not self.problems else "FAIL",
            "problems": self.problems,
            "stop_reason": self.stop_reason,
            "samples": self.samples,
            "summary": {
                "samples": len(self.samples),
                "uptime_start_s": uptimes[0] if uptimes else None,
                "uptime_end_s": uptimes[-1] if uptimes else None,
                "temp_max_c": max(temps) if temps else None,
                "battery_start_pct": batteries[0] if batteries else None,
                "battery_end_pct": batteries[-1] if batteries else None,
                "mem_available_growth_pct": growth,
            },
        }


# Zones that report a limit rather than a temperature: the limit management
# hardware and the rail/current levels always sit at their configured trip point.
LIMIT_ZONE_MARKERS = ("lmh", "-lvl", "lvl0", "lvl1", "lvl2", "ibat", "vbat", "vph", "bcl")

BATTERY_RE = re.compile(r"(?P<pct>\d+)%\s+(?P<status>\w+).*?(?P<temp>-?\d+(?:\.\d+)?)C")


def _sample(device: Device) -> dict[str, Any]:
    sample = snapshot(device)
    compact: dict[str, Any] = {
        "taken": sample.get("taken"),
        "uptime_s": sample.get("uptime_s"),
        "loadavg": sample.get("loadavg"),
    }
    mem = sample.get("meminfo_kb") or {}
    if "MemAvailable" in mem:
        compact["mem_available_kb"] = mem["MemAvailable"]
    status = sample.get("status") or {}
    battery = status.get("battery")
    if battery:
        match = BATTERY_RE.search(str(battery))
        if match:
            compact["battery_pct"] = int(match.group("pct"))
            compact["battery_status"] = match.group("status")
            compact["battery_temp_c"] = float(match.group("temp"))
        compact["battery_line"] = str(battery)
    if status.get("gpu.cur"):
        compact["gpu_cur_hz"] = status.get("gpu.cur")
    try:
        thermal = device.section("thermal")
    except QtpError:
        thermal = {}
    zone_temps = []
    limit_zones = 0
    for key, value in thermal.items():
        if not key.startswith("zone."):
            continue
        text = str(value)
        if not text.endswith("C"):
            continue
        name = text[:-1].rsplit(None, 1)[0] if " " in text else ""
        if any(marker in name for marker in LIMIT_ZONE_MARKERS):
            limit_zones += 1
            continue
        try:
            zone_temps.append(float(text[:-1].split()[-1]))
        except ValueError:
            continue
    hot = [value for value in zone_temps if value > 0]
    compact["temp_c"] = max(hot) if hot else None
    compact["thermal_zones"] = len(zone_temps) + limit_zones
    compact["limit_zones_skipped"] = limit_zones
    return compact


def run(device: Device, profile: Profile) -> EnduranceResult:
    result = EnduranceResult(profile=profile.as_dict())
    deadline = time.monotonic() + profile.minutes * 60.0
    previous_uptime: float | None = None
    while True:
        try:
            sample = _sample(device)
        except QtpError as exc:
            result.stop_reason = f"transport failure: {exc}"
            result.problems.append(result.stop_reason)
            break
        result.samples.append(sample)
        uptime = sample.get("uptime_s")
        if uptime is not None and previous_uptime is not None and uptime < previous_uptime:
            result.stop_reason = "device rebooted during the profile"
            result.problems.append(result.stop_reason)
            break
        if uptime is not None:
            previous_uptime = uptime
        temp = sample.get("temp_c")
        if temp is not None and temp > profile.max_temp_c:
            result.stop_reason = f"thermal stop: {temp:.1f} C over {profile.max_temp_c} C"
            result.problems.append(result.stop_reason)
            break
        battery = sample.get("battery_pct")
        if battery is not None and battery < profile.min_battery_pct:
            result.stop_reason = (f"battery stop: {battery}% under the "
                                  f"{profile.min_battery_pct}% floor")
            result.problems.append(result.stop_reason)
            break
        if time.monotonic() >= deadline:
            break
        time.sleep(profile.interval)
    summary = result.as_dict()["summary"]
    growth = summary["mem_available_growth_pct"]
    if growth is not None and growth < -profile.max_memory_growth_pct:
        result.problems.append(
            f"available memory fell {abs(growth):.2f}% over the profile")
    return result
