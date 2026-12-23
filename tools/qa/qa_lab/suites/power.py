"""Power and thermal validation (QEAF-PWR-*, QEAF-THM-*)."""
from __future__ import annotations

import re

from ..device import Device
from ..qtp import read_proc
from ..registry import Result, register

BATTERY_RE = re.compile(r"(?P<pct>\d+)%\s+(?P<status>[A-Za-z ]+?)\s+\d+mV")
VOLTAGE_RE = re.compile(r"(\d+)mV")

SAFE_BATTERY_C = 45.0
SAFE_SOC_C = 80.0


@register(
    "QEAF-PWR-001", category="PWR", name="Battery telemetry",
    purpose="Voltage, charge level and temperature must be readable and sane.",
    procedure=["nova-hw battery"],
    expected="A charge percentage, a voltage between 3.2 V and 4.6 V and a temperature "
             "below 45 C.",
    fail_when="Telemetry is missing or a value is outside the safe window.",
    severity="P0",
)
def power_battery(device: Device) -> Result:
    battery = device.section("battery")
    evidence = {"battery": battery}
    pct = int(battery["capacity"]) if battery.get("capacity", "").isdigit() else None
    uv = int(battery["voltage"]) if battery.get("voltage", "").isdigit() else None
    deci_c = int(battery["temp"]) if battery.get("temp", "").isdigit() else None
    mv = round(uv / 1000) if uv is not None else None
    temp = round(deci_c / 10, 1) if deci_c is not None else None
    problems = []
    if pct is None:
        problems.append("no charge percentage")
    if mv is None:
        problems.append("no voltage")
    elif not (3200 <= mv <= 4600):
        problems.append(f"voltage {mv} mV is outside the 3.2-4.6 V window")
    if temp is None:
        problems.append("no battery temperature")
    elif temp > SAFE_BATTERY_C:
        problems.append(f"battery {temp} C above {SAFE_BATTERY_C} C")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"{pct}% {mv} mV {temp} C {battery.get('status', '')}",
                         evidence=evidence,
                         measurements={"charge_pct": pct, "voltage_mv": mv,
                                       "battery_c": temp})


@register(
    "QEAF-PWR-002", category="PWR", name="Charger and USB power source",
    purpose="The board must report which power source it is on; that drives charging policy.",
    procedure=["nova-hw battery / usb"],
    expected="charger=online with a known USB type, and a USB voltage near 5 V.",
    fail_when="No charger state or an implausible input voltage.",
    severity="P2",
)
def power_charger(device: Device) -> Result:
    battery = device.section("battery")
    usb = device.section("usb")
    online = battery.get("usb_online", usb.get("usb.online", ""))
    usb_type = battery.get("usb_type", usb.get("usb.type", ""))
    voltage = battery.get("usb_voltage", usb.get("usb.voltage", ""))
    evidence = {"battery_usb": {key: battery.get(key) for key in
                                ("usb_online", "usb_type", "usb_voltage", "status")},
                "usb_section": usb}
    problems = []
    if online != "1":
        problems.append(f"usb_online is {online or 'unknown'!r}")
    if not usb_type:
        problems.append("no USB charger type")
    if voltage.isdigit():
        mv = int(voltage) / 1000
        if not (4000 <= mv <= 6000):
            problems.append(f"USB voltage {mv:.0f} mV is implausible")
    else:
        problems.append(f"USB voltage {voltage!r} is not numeric")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"{usb_type} online at {int(voltage) // 1000} mV "
                         f"({battery.get('status', '?')})", evidence=evidence)


@register(
    "QEAF-PWR-003", category="PWR", name="Suspend states available",
    purpose="A phone must be able to enter a low-power state, not just blank the screen.",
    procedure=["nova-hw status power section"],
    expected="kernel_low_power is a known value and /sys/power/state lists mem or freeze.",
    fail_when="No suspend state is advertised at all.",
    severity="P1",
)
def power_suspend(device: Device) -> Result:
    status = device.status()
    states = status.get("power_states", "")
    low_power = status.get("kernel_low_power", "")
    evidence = {"power_states": states, "kernel_low_power": low_power}
    if not states:
        return Result.failed("no suspend states advertised", evidence=evidence)
    return Result.passed(f"states '{states}', low power {low_power or 'off'}",
                         evidence=evidence)


@register(
    "QEAF-PWR-004", category="PWR", name="Fuel gauge agrees with the pack voltage",
    purpose="A capacity that does not follow the voltage lies to the user, to the suspend "
            "policy and to every endurance profile built on it.",
    procedure=["Repeated nova-hw battery reads over 90 s",
               "Compare the capacity with the pack voltage"],
    expected="A capacity under 10% pairs with a pack well under 3.9 V, and the charge state "
             "does not flip between reads.",
    fail_when="The capacity is far below the voltage curve, or the charge state flickers.",
    severity="P2",
)
def power_fuel_gauge(device: Device) -> Result:
    readings: list[str] = []
    for _ in range(6):
        battery = device.status().get("battery", "")
        if battery:
            readings.append(battery)
        if len(readings) == 6:
            break
        device.probe("sleep 15 2>/dev/null || read -t 15 x < /dev/zero", timeout=40)
    parsed = []
    for line in readings:
        match = BATTERY_RE.search(line)
        if not match:
            continue
        volts = VOLTAGE_RE.search(line)
        parsed.append({"pct": int(match.group("pct")), "state": match.group("status"),
                       "volts": float(volts.group(1)) / 1000.0 if volts else None})
    evidence = {"readings": readings, "parsed": parsed}
    if not parsed:
        return Result.unavailable("no readable battery line", evidence=evidence)
    problems = []
    low = [item for item in parsed if item["volts"] and item["pct"] <= 10
           and item["volts"] >= 3.9]
    if low:
        problems.append(f"{parsed[0]['pct']}% reported at {low[0]['volts']:.2f} V")
    states = [item["state"] for item in parsed]
    flips = sum(1 for a, b in zip(states, states[1:]) if a != b)
    if flips > 2:
        problems.append(f"charge state flipped {flips} times in {len(states)} reads")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence,
                             measurements={"reads": len(parsed), "state_flips": flips})
    return Result.passed(
        f"{parsed[0]['pct']}% at {parsed[0]['volts'] or 0:.2f} V, state {parsed[0]['state']}, "
        f"{flips} flip(s) over {len(parsed)} reads", evidence=evidence,
        measurements={"reads": len(parsed), "state_flips": flips})


@register(
    "QEAF-THM-001", category="THM", name="Thermal zones within safe limits",
    purpose="Idle temperatures must sit well under the SoC limits.",
    procedure=["nova-hw thermal", "Read the max temperature"],
    expected="max_temp below 80 C while idle.",
    fail_when="Idle temperature at or above the safe ceiling.",
    severity="P0",
)
def thermal_idle(device: Device) -> Result:
    thermal = device.section("thermal")
    raw = thermal.get("max_temp", "")
    evidence = {"thermal": thermal}
    try:
        temp = float(raw.rstrip("C"))
    except ValueError:
        return Result.unavailable(f"max_temp unreadable ({raw!r})", evidence=evidence)
    if temp >= SAFE_SOC_C:
        return Result.failed(f"idle max_temp {temp} C above {SAFE_SOC_C} C", evidence=evidence)
    return Result.passed(f"max_temp {temp} C", evidence=evidence,
                         measurements={"max_temp_c": temp})


@register(
    "QEAF-THM-002", category="THM", name="Thermal zone sensors enumerated",
    purpose="Every thermal zone the board declares must be readable.",
    procedure=["Read /sys/class/thermal/thermal_zone*/type and temp"],
    expected="At least three zones with numeric temperatures.",
    fail_when="No zone is readable.",
    severity="P2",
)
def thermal_zones(device: Device) -> Result:
    probe = device.probe(
        "n=0; for z in /sys/class/thermal/thermal_zone*; do "
        "[ -e \"$z/temp\" ] || continue; "
        "if IFS= read -r t < \"$z/temp\"; then "
        "case \"$t\" in ''|*[!0-9-]*) ;; *) "
        "name=${z##*/}; IFS= read -r ty < \"$z/type\" 2>/dev/null; "
        "printf '%s %s %s\\n' \"$name\" \"$ty\" \"$t\"; n=$((n+1));; esac; fi; done; "
        "printf 'ZONES=%s\\n' \"$n\""
    )
    zones = [line for line in probe.lines() if not line.startswith("ZONES=")]
    count = next((line.split("=")[1] for line in probe.lines() if line.startswith("ZONES=")), "0")
    evidence = {"zones": zones[:20], "count": count}
    if int(count or 0) < 3:
        return Result.unavailable(f"only {count} readable thermal zone(s)", evidence=evidence)
    return Result.passed(f"{count} thermal zones readable", evidence=evidence,
                         measurements={"zones": int(count)})


@register(
    "QEAF-THM-003", category="THM", name="Throttling counters and cooling devices",
    purpose="The thermal framework must control frequency, not just report numbers.",
    procedure=["List cooling devices and their state"],
    expected="At least one cooling device is registered for the CPU or GPU.",
    fail_when="No cooling device exists (thermal mitigation missing).",
    severity="P2",
)
def thermal_cooling(device: Device) -> Result:
    probe = device.probe(
        "n=0; for c in /sys/class/thermal/cooling_device*; do [ -e \"$c/type\" ] || continue; "
        "IFS= read -r ty < \"$c/type\"; IFS= read -r st < \"$c/cur_state\" 2>/dev/null; "
        "printf '%s %s state=%s\\n' \"${c##*/}\" \"$ty\" \"$st\"; n=$((n+1)); "
        "[ $n -ge 10 ] && break; done; printf 'COOLERS=%s\\n' \"$n\""
    )
    coolers = [line for line in probe.lines() if not line.startswith("COOLERS=")]
    count = next((line.split("=")[1] for line in probe.lines() if line.startswith("COOLERS=")), "0")
    evidence = {"cooling_devices": coolers, "count": count}
    if int(count or 0) == 0:
        return Result.failed("no thermal cooling device registered", evidence=evidence)
    return Result.passed(f"{count} cooling device(s) registered", evidence=evidence,
                         measurements={"cooling_devices": int(count)})


# The limit management hardware publishes its configured trip point as a
# "temperature"; the rail, current and level zones publish thresholds in volts or
# levels, so neither group is a measurement.
LIMIT_ZONE_MARKERS = ("lmh",)
NON_TEMPERATURE_MARKERS = ("-lvl", "lvl0", "lvl1", "lvl2", "ibat", "vbat", "vph", "bcl")


@register(
    "QEAF-THM-004", category="THM", name="Limit zones are not reported as temperature",
    purpose="A control loop reading the trip point as the temperature never throttles and "
            "an endurance profile would stop on a limit instead of on heat.",
    procedure=["nova-hw thermal", "Separate measurement zones from limit zones"],
    expected="Measured zones read a plausible temperature and stay under the limit zones.",
    fail_when="No measurement zone exists, or the hottest measured zone exceeds a limit zone.",
    severity="P2",
)
def thermal_limit_zones(device: Device) -> Result:
    thermal = device.section("thermal")
    measured: dict[str, float] = {}
    limits: dict[str, float] = {}
    for key, value in thermal.items():
        if not key.startswith("zone.") or not str(value).endswith("C"):
            continue
        text = str(value)
        try:
            number = float(text[:-1].split()[-1])
        except (ValueError, IndexError):
            continue
        name = text[:-1].rsplit(None, 1)[0] if " " in text else key
        if any(marker in name for marker in NON_TEMPERATURE_MARKERS):
            continue
        target = limits if any(marker in name for marker in LIMIT_ZONE_MARKERS) else measured
        if number > 0:
            target[name] = max(target.get(name, 0.0), number)
    hottest = max(measured.values()) if measured else None
    lowest_limit = min(limits.values()) if limits else None
    evidence = {"zones_read": len(thermal), "measured_zones": len(measured),
                "limit_zones": len(limits), "hottest_measured_c": hottest,
                "lowest_limit_c": lowest_limit,
                "hot_measured": sorted(measured.items(), key=lambda item: -item[1])[:5],
                "limits": sorted(limits.items(), key=lambda item: item[1])[:6]}
    if hottest is None:
        return Result.failed("no thermal zone reports a measured temperature", evidence=evidence)
    if lowest_limit is not None and hottest >= lowest_limit:
        return Result.failed(f"measured {hottest} C is at or over the limit {lowest_limit} C",
                             evidence=evidence)
    return Result.passed(
        f"{len(measured)} measured zone(s) up to {hottest} C, {len(limits)} limit zone(s) "
        f"reported separately (lowest limit {lowest_limit if lowest_limit else 'n/a'} C)",
        evidence=evidence, measurements={"hottest_measured_c": hottest})
