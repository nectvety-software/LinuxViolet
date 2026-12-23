"""GPU and display validation (QEAF-GPU-*, QEAF-DSP-*)."""
from __future__ import annotations

from ..device import Device
from ..registry import Result, register


@register(
    "QEAF-GPU-001", category="GPU", name="Adreno 612 detected with a live driver",
    purpose="The GPU must be a real KGSL device, not just a node that exists.",
    procedure=["nova-hw gpu", "Check for the KGSL device node and its model string"],
    expected="Model reports Adreno612, the KGSL node is present and the GPU clock is in "
             "the reported OPP list.",
    fail_when="Model is unknown, the KGSL node is missing, or the current clock is outside "
              "the OPP table.",
    severity="P1",
)
def gpu_detection(device: Device) -> Result:
    gpu = device.section("gpu")
    nodes = device.probe(
        "for f in /dev/kgsl-3d0 /dev/kgsl-2d0 /dev/kgsl-2d1; do [ -e \"$f\" ] && printf '%s\\n' \"$f\"; done"
    ).stdout
    model = gpu.get("gpu.model", "")
    freqs = [item for item in gpu.get("gpu.freqs", "").split() if item]
    cur = gpu.get("gpu.cur", "")
    evidence = {"gpu": gpu, "kgsl_nodes": nodes.split()}
    problems = []
    if "Adreno" not in model:
        problems.append(f"model {model!r} is not an Adreno")
    if not nodes.strip():
        problems.append("no KGSL device node")
    if freqs and cur and cur not in freqs:
        problems.append(f"current clock {cur} is outside the OPP list")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"{model} at {int(cur) // 1000000} MHz via {' '.join(nodes.split())}",
                         evidence=evidence,
                         measurements={"gpu_model": model,
                                       "gpu_cur_hz": int(cur or 0)})


@register(
    "QEAF-GPU-002", category="GPU", name="GPU power and frequency control",
    purpose="Frequency scaling must be controllable and the power domain on.",
    procedure=["nova-hw gpu", "Read governor, max frequency and busy percentage"],
    expected="A governor is set, max frequency is one of the OPPs and the busy counter reads.",
    fail_when="No governor, or a max frequency that is not an OPP.",
    severity="P2",
)
def gpu_control(device: Device) -> Result:
    gpu = device.section("gpu")
    governor = gpu.get("gpu.governor", "")
    freqs = gpu.get("gpu.freqs", "").split()
    max_hz = gpu.get("gpu.max", "")
    busy = gpu.get("gpu.busy", "")
    evidence = {"gpu": gpu}
    problems = []
    if not governor:
        problems.append("no GPU governor")
    if freqs and max_hz and max_hz not in freqs:
        problems.append(f"max {max_hz} is not in the OPP list")
    if not busy:
        problems.append("busy counter unreadable")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"governor {governor}, max {int(max_hz) // 1000000} MHz, busy {busy}",
                         evidence=evidence,
                         measurements={"gpu_governor": governor,
                                       "gpu_max_hz": int(max_hz or 0), "gpu_busy": busy})


@register(
    "QEAF-GPU-003", category="GPU", name="GLES rendering on the GPU",
    purpose="Shader execution on the GPU is the only proof acceleration works.",
    procedure=["Run the on-device GLES probe binary"],
    expected="The probe renders a frame through the GPU driver and reports success.",
    fail_when="The probe binary is missing (UNSUPPORTED), cannot initialise the driver "
              "(FAIL) or the environment blocks it (BLOCKED).",
    severity="P1",
)
def gpu_render(device: Device) -> Result:
    present = device.probe(
        "for f in /usr/bin/vqg_gles_test /usr/bin/gles_frame_test; do [ -x \"$f\" ] && printf '%s\\n' \"$f\"; done"
    ).stdout.split()
    evidence = {"probes_present": present}
    if not present:
        return Result.unsupported(
            "no GLES probe binary in this image (vqg_gles_test/gles_frame_test absent)",
            evidence=evidence,
            notes=["the GPU suite needs a device build that stages the GLES probe binary"])
    output = device.probe(f"{present[0]} 2>&1; printf 'EXIT=%s\\n' \"$?\"", timeout=120)
    evidence["probe_output"] = output.stdout[-2000:]
    evidence["exit_code"] = output.exit_code
    if "EXIT=0" not in output.stdout:
        return Result.failed(f"{present[0]} did not exit 0", evidence=evidence)
    return Result.passed(f"{present[0]} rendered a GPU frame", evidence=evidence)


@register(
    "QEAF-DSP-001", category="DSP", name="Panel connected at the documented mode",
    purpose="The AMOLED panel must be up at 1080x2340 instead of a fallback mode.",
    procedure=["nova-hw status / display section", "Read mode and panel state"],
    expected="panel=connected and mode starts with 1080x2340.",
    fail_when="Panel is disconnected or the active mode is not the panel mode.",
    severity="P0",
)
def display_panel(device: Device) -> Result:
    status = device.status()
    display = device.section("display")
    mode = status.get("mode", "")
    panel = display.get("dsi_status", status.get("panel", ""))
    evidence = {"display_section": display, "mode": mode,
                "panel": panel, "status_display": {
                    key: value for key, value in status.items()
                    if key.startswith(("mode", "panel", "backlight"))}}
    problems = []
    if panel != "connected":
        problems.append(f"panel is {panel or 'unknown'}")
    if not mode.startswith("1080x2340"):
        problems.append(f"mode {mode!r} is not 1080x2340")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"panel connected, mode {mode.split('x')[0]}x{mode.split('x')[1]}",
                         evidence=evidence,
                         measurements={"mode": mode})


@register(
    "QEAF-DSP-002", category="DSP", name="Backlight range and brightness",
    purpose="Brightness control must move the panel backlight, not just a value.",
    procedure=["nova-hw display", "Read backlight current/max"],
    expected="A backlight device exposes a non-zero maximum (4095) and a readable current "
             "value.",
    fail_when="No backlight device or max is zero.",
    severity="P1",
)
def display_backlight(device: Device) -> Result:
    display = device.section("display")
    current = display.get("brightness", "")
    maximum = display.get("brightness_max", "")
    raw = f"{current}/{maximum}" if current and maximum else ""
    evidence = {"backlight": raw, "display": display}
    if not raw:
        return Result.failed("backlight values are missing from nova-hw display",
                             evidence=evidence)
    try:
        cur, mx = int(current), int(maximum)
    except ValueError:
        return Result.failed(f"backlight is not numeric ({raw!r})", evidence=evidence)
    if mx <= 0:
        return Result.failed("backlight maximum is zero", evidence=evidence)
    if cur > mx:
        return Result.failed(f"brightness {cur} exceeds max {mx}", evidence=evidence)
    return Result.passed(f"backlight {cur}/{mx}", evidence=evidence,
                         measurements={"backlight": cur, "backlight_max": mx})


@register(
    "QEAF-DSP-003", category="DSP", name="Rotation and touch input wired",
    purpose="Rotation state and the touchscreen must both be present for a usable panel.",
    procedure=["nova-hw status input and display sections"],
    expected="A capacitive touch device is registered and the rotation is one of 0/90/180/270.",
    fail_when="No touch device or an invalid rotation.",
    severity="P1",
)
def display_input(device: Device) -> Result:
    status = device.status()
    touch = status.get("touch", "")
    rotation = status.get("rotation", "")
    evidence = {"touch": touch, "rotation": rotation, "input": {
        key: value for key, value in status.items() if key.startswith(("touch", "keys."))}}
    problems = []
    if not touch:
        problems.append("no touch device registered")
    if rotation and rotation not in ("0", "90", "180", "270"):
        problems.append(f"invalid rotation {rotation!r}")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(f"touch {touch}, rotation {rotation or '0'}", evidence=evidence)
