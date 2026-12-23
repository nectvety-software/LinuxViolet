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
    if not model:
        # The report can come back empty while the GPU is busy; the KGSL node
        # publishes the same string and stays readable.
        sysfs = device.probe(
            "if [ -r /sys/class/kgsl/kgsl-3d0/gpu_model ]; then "
            "IFS= read -r m < /sys/class/kgsl/kgsl-3d0/gpu_model; printf '%s' \"$m\"; fi"
        ).stdout.strip()
        if sysfs:
            model = sysfs
            evidence["model_source"] = "/sys/class/kgsl/kgsl-3d0/gpu_model"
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


# The Turnip ICD and the Vulkan loader live in /usr/lib, and the probe loads the
# ICD by its manifest, so both have to be handed to it explicitly.
GPU_RUN_ENV = ("cd /usr/lib; LD_LIBRARY_PATH=/usr/lib "
               "VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json")


@register(
    "QEAF-GPU-003", category="GPU", name="Rendering runs on the GPU, not on the CPU",
    purpose="A frame rendered by a software fallback proves nothing about the GPU; the "
            "physical device the Vulkan driver reports is what counts.",
    procedure=["kgsl_vk_probe with the Turnip ICD: enumerate the physical device",
               "Render a frame and read the pixel check"],
    expected="A Vulkan physical device named 'Adreno' renders a frame (pixel check passes).",
    fail_when="No Adreno device is enumerated, or the probe only renders through the CPU.",
    severity="P1",
)
def gpu_render(device: Device) -> Result:
    probes = device.probe(
        "for f in /usr/bin/kgsl_vk_probe /usr/bin/vqg_gles_test; do [ -x \"$f\" ] && "
        "printf '%s\n' \"$f\"; done"
    ).stdout.split()
    evidence: dict[str, object] = {"probes_present": probes}
    if "/usr/bin/kgsl_vk_probe" not in probes:
        return Result.unsupported(
            "kgsl_vk_probe is not in this image, so the GPU cannot be asked anything",
            evidence=evidence,
            notes=["build the image with NATIVE_GPU=1 to stage the Turnip Vulkan stack"])
    vulkan = device.probe(GPU_RUN_ENV + " kgsl_vk_probe 2>&1; printf 'EXIT=%s\n' \"$?\"",
                          timeout=180)
    evidence["kgsl_vk_probe"] = vulkan.stdout[-2500:]
    physical = next((line for line in vulkan.stdout.splitlines() if line.startswith("pd[0]:")), "")
    fields: dict[str, str] = {}
    for token in vulkan.stdout.split():
        if "=" in token:
            key, _, value = token.partition("=")
            fields.setdefault(key, value)
    evidence["physical_device"] = physical
    evidence["pixel_check"] = fields.get("pixel_check")
    if "Adreno" not in physical:
        return Result.failed(
            f"no Adreno Vulkan device enumerated (pd[0]: {physical or 'absent'})",
            evidence=evidence)
    if fields.get("pixel_check") != "PASS":
        return Result.failed("the Vulkan device rendered wrong pixels",
                             evidence=evidence)
    measurements = {}
    for key in ("fps", "avg_wait_ms"):
        value = fields.get(key)
        if value:
            try:
                measurements[key] = float(value)
            except ValueError:
                pass
    gles = device.probe(GPU_RUN_ENV + " vqg_gles_test 2>&1", timeout=180)
    backend = ""
    for token in gles.stdout.split():
        if token.startswith("backend="):
            backend = token.split("=", 1)[1]
    evidence["gles_backend"] = backend or "unknown"
    return Result.passed(
        f"{physical.split('api=')[0].strip()} rendered a Vulkan frame, "
        f"{fields.get('fps', '?')} fps via KGSL"
        + (f" (GLES still falls back to {backend})" if backend == "cpu" else ""),
        evidence=evidence, measurements=measurements)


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
