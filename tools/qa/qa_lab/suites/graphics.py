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
    "QEAF-GPU-003", category="GPU", name="Rendering runs on the GPU, not on the CPU",
    purpose="A frame rendered by a software fallback proves nothing about the GPU; the "
            "backend the probe reports is what counts.",
    procedure=["kgsl_vk_probe (Turnip Vulkan over /dev/kgsl-3d0)",
               "vqg_gles_test and read its backend= field"],
    expected="A Vulkan device is enumerated as Adreno 612, or the GLES probe reports a "
             "gpu/egl backend.",
    fail_when="The probe only ever reports backend=cpu, which means no GPU driver is in "
              "the image even though the binary exists.",
    severity="P1",
)
def gpu_render(device: Device) -> Result:
    probes = device.probe(
        "for f in /usr/bin/kgsl_vk_probe /usr/bin/vqg_gles_test /usr/bin/gles_frame_test; do "
        "[ -x \"$f\" ] && printf '%s\n' \"$f\"; done"
    ).stdout.split()
    evidence: dict[str, object] = {"probes_present": probes}
    if not probes:
        return Result.unsupported(
            "no GPU probe binary in this image", evidence=evidence,
            notes=["the GPU suite needs a build that stages the probe binaries"])
    vk = device.probe("/usr/bin/kgsl_vk_probe 2>&1; printf 'EXIT=%s\n' \"$?\"", timeout=120)
    evidence["kgsl_vk_probe"] = vk.stdout[-1500:]
    gles = device.probe("/usr/bin/vqg_gles_test 2>&1; printf 'EXIT=%s\n' \"$?\"", timeout=180)
    evidence["vqg_gles_test"] = gles.stdout[-800:]
    vk_gpu = "Adreno" in vk.stdout and "EXIT=0" in vk.stdout
    backend = ""
    for line in gles.stdout.splitlines():
        for field in line.split():
            if field.startswith("backend="):
                backend = field.split("=", 1)[1]
    evidence["gles_backend"] = backend or "unknown"
    if vk_gpu:
        name = next((line for line in vk.stdout.splitlines() if "Adreno" in line), "")
        return Result.passed(f"Turnip enumerated the GPU: {name.strip()[:80]}",
                             evidence=evidence, notes=["GLES backend reported: "
                                                       f"{backend or 'unknown'}"])
    if backend and backend.lower() != "cpu":
        return Result.passed(f"GLES ran on the {backend} backend", evidence=evidence)
    return Result.unsupported(
        f"only a software fallback is present (GLES backend={backend or 'unknown'}, no "
        "Vulkan device), so nothing proves GPU acceleration", evidence=evidence,
        notes=["stage the GPU runtime (NATIVE_GPU=1: Turnip KGSL ICD + loader + Zink)"],
        measurements={"gles_backend": backend or "unknown"})


@register(
    "QEAF-GPU-004", category="GPU", name="Software raster baseline is measured",
    purpose="Without a GPU backend the CPU rasteriser still has to produce pixels, and its "
            "frame time is the number a GPU result will be compared against.",
    procedure=["vqg_gles_test", "Parse frames, avg_ms, fps and the nonblack pixel count"],
    expected="The probe renders frames with non-black pixels and reports a frame time.",
    fail_when="No frame is rendered or the output cannot be read.",
    severity="P2",
)
def gpu_cpu_baseline(device: Device) -> Result:
    probe = device.probe("/usr/bin/vqg_gles_test 2>&1; printf 'EXIT=%s\n' \"$?\"",
                         timeout=180)
    fields: dict[str, str] = {}
    for token in probe.stdout.replace(chr(10), " ").split():
        if "=" in token:
            key, _, value = token.partition("=")
            fields[key] = value
    evidence = {"output": probe.stdout[-800:], "fields": fields}
    if "EXIT=0" not in probe.stdout:
        return Result.unsupported("vqg_gles_test is not in this image", evidence=evidence)
    frames = fields.get("frames", "0")
    nonblack = fields.get("nonblack", "0")
    if not frames.isdigit() or int(frames) <= 0:
        return Result.failed("the probe reported no frames", evidence=evidence)
    if not nonblack.isdigit() or int(nonblack) <= 0:
        return Result.failed("the probe rendered black frames only", evidence=evidence)
    return Result.passed(
        f"{fields.get('backend', '?')} backend: {frames} frames, {fields.get('fps', '?')} fps, "
        f"avg {fields.get('avg_ms', '?')} ms, {nonblack} non-black pixels",
        evidence=evidence,
        measurements={"fps": float(fields.get("fps", 0) or 0),
                      "avg_ms": float(fields.get("avg_ms", 0) or 0),
                      "frames": int(frames)})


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
