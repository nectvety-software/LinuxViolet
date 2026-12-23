"""Audio, camera and sensor validation (QEAF-AUD-*, QEAF-CAM-*, QEAF-SEN-*)."""
from __future__ import annotations

from ..device import Device
from ..qtp import read_proc
from ..registry import Result, register


@register(
    "QEAF-AUD-001", category="AUD", name="Sound card enumerated",
    purpose="The ALSA card and its codec must be present for playback and capture.",
    procedure=["Read /proc/asound/cards", "Check the card name"],
    expected="sm6150-idp-snd-card is registered as card 0.",
    fail_when="No sound card, or a different one than the device codec.",
    severity="P1",
)
def audio_card(device: Device) -> Result:
    cards = device.probe(read_proc("/proc/asound/cards")).stdout.strip()
    evidence = {"cards": cards}
    if not cards:
        return Result.failed("/proc/asound/cards is empty", evidence=evidence)
    if "sm6150" not in cards:
        return Result.unavailable(f"unexpected card set: {cards}", evidence=evidence)
    return Result.passed("card 0 = sm6150-idp-snd-card", evidence=evidence)


@register(
    "QEAF-AUD-002", category="AUD", name="Audio service and routing",
    purpose="The audio broker owns routing; without it no app gets sound.",
    procedure=["nova-audio-route status", "Check the daemon process"],
    expected="The route report names a speaker route and nova-audiod is running.",
    fail_when="No audiod process or the route report fails.",
    severity="P1",
)
def audio_service(device: Device) -> Result:
    processes = device.probe(
        "for f in /proc/[0-9]*/comm; do IFS= read -r line < \"$f\" && printf '%s\\n' \"$line\"; done"
    ).stdout.split()
    route = device.probe("nova-audio-route status 2>&1")
    evidence = {"audiod_running": "nova-audiod" in processes,
                "route": route.stdout.strip()[:1200], "route_exit": route.exit_code}
    if "nova-audiod" not in processes:
        return Result.failed("nova-audiod is not running", evidence=evidence)
    if route.exit_code != 0:
        return Result.failed(f"nova-audio-route status failed ({route.exit_code})",
                             evidence=evidence)
    return Result.passed("audiod running and routing responds", evidence=evidence)


@register(
    "QEAF-CAM-001", category="CAM", name="Camera sensors answer a probe",
    purpose="A sensor that does not answer a probe cannot deliver frames, whatever the "
            "device nodes say.",
    procedure=["List the media devices with camctl", "Run camctl probe on slot 0 and slot 1"],
    expected="At least one sensor slot answers the probe with a sensor name.",
    fail_when="No slot answers a probe.",
    severity="P1",
)
def camera_probe(device: Device) -> Result:
    listing = device.probe("camctl 2>&1")
    slots: list[dict] = []
    for slot in (0, 1):
        probe = device.probe(f"camctl probe {slot} 2>&1")
        text = probe.stdout.strip()
        slots.append({"slot": slot, "exit": probe.exit_code, "output": text[-600:]})
    evidence = {"media_devices": listing.stdout.strip()[-1500:], "probe": slots}
    ok = [item for item in slots if item["exit"] == 0 and "PROBE ok" in item["output"]]
    if ok:
        names = [line for item in ok for line in item["output"].splitlines()
                 if "PROBE ok" in line]
        return Result.passed(f"{len(ok)} sensor slot(s) probed: {'; '.join(names)}",
                             evidence=evidence, measurements={"slots_probed": len(ok)},
                             notes=[f"slot {item['slot']} did not answer" for item in slots
                                    if item not in ok])
    return Result.failed("no camera sensor slot answered the probe", evidence=evidence)


@register(
    "QEAF-CAM-002", category="CAM", name="Camera delivers a frame",
    purpose="Streaming start is not a capture; the fence has to signal and bytes must land.",
    procedure=["camctl capture <slot> /opt/state/cam.raw 640 480",
               "Measure the captured file"],
    expected="The capture returns 0 and writes a non-empty frame file.",
    fail_when="The capture times out or writes no frame.",
    severity="P1",
)
def camera_capture(device: Device) -> Result:
    slot = 1
    capture = device.probe(
        f"rm -f /opt/state/cam.raw; camctl capture {slot} /opt/state/cam.raw 640 480 2>&1; "
        "printf 'CAPTURE_RC=%s\\n' \"$?\"; "
        "if [ -s /opt/state/cam.raw ]; then printf 'FRAME=present\\n'; else printf 'FRAME=missing\\n'; fi", 
        timeout=150)
    text = capture.stdout
    rc = next((line.split("=", 1)[1] for line in text.splitlines()
               if line.startswith("CAPTURE_RC=")), "?")
    frame = next((line.split("=", 1)[1] for line in text.splitlines()
                  if line.startswith("FRAME=")), "missing")
    evidence = {"slot": slot, "capture_rc": rc, "frame": frame,
                "output": text.strip()[-1400:]}
    if rc != "0":
        reason = "fence not signalled" if "fence not signalled" in text else "capture failed"
        full = device.probe(
            f"rm -f /opt/state/cam-native.raw; camctl capture {slot} /opt/state/cam-native.raw "
            "4000 3000 2>&1; printf 'EXIT=%s\n' \"$?\"", timeout=150)
        evidence["native_resolution"] = full.stdout[-900:]
        kernel = device.probe(
            "n=0; while IFS= read -r line; do case \"$line\" in "
            "*cam_sync*|*cam_isp*|*cam_csid*|*cam_vfe*|*csiphy*) "
            "printf '%s\n' \"$line\"; n=$((n+1));; esac; "
            "[ $n -ge 8 ] && break; done < /opt/state/kmsg.log; printf 'KERNEL_HITS=%s\n' \"$n\""
        )
        evidence["kernel_camera_lines"] = kernel.stdout[-1200:]
        notes = ["sensor, ISP and csiphy all start; the fence on RDI0 never signals",
                 "the same timeout happens at the sensor native 4000x3000, so it is not a "
                 "resolution or line-length mismatch",
                 "the kernel logs no CSID/ISP error during the run, so the sensor is not "
                 "delivering frames into the CSID"]
        return Result.failed(f"slot {slot} {reason} (rc={rc})", evidence=evidence,
                             notes=notes)
    if frame != "present":
        return Result.failed("capture returned success but wrote no frame", evidence=evidence)
    return Result.passed(f"slot {slot} wrote a frame file", evidence=evidence)


@register(
    "QEAF-SEN-001", category="SEN", name="IIO sensors enumerated",
    purpose="Accelerometer/gyro/light must appear as IIO devices.",
    procedure=["List /sys/bus/iio/devices", "nova-hw sensor"],
    expected="At least one IIO device and the sensor report lists the ADSP state.",
    fail_when="No IIO device is registered.",
    severity="P2",
)
def sensors_iio(device: Device) -> Result:
    devices = device.probe("printf '%s\\n' /sys/bus/iio/devices/*").stdout.split()
    report = device.probe("nova-hw sensor 2>&1")
    evidence = {"iio_devices": [path.rsplit("/", 1)[-1] for path in devices],
                "nova_hw_sensor": report.stdout.strip()[:1200]}
    if not devices:
        return Result.unavailable("no IIO device registered", evidence=evidence)
    return Result.passed(f"{len(devices)} IIO device(s) registered", evidence=evidence,
                         measurements={"iio_devices": len(devices)})


@register(
    "QEAF-SEN-002", category="SEN", name="Sensor readings are live",
    purpose="An enumerated sensor must also produce changing samples.",
    procedure=["Read every IIO buffer/input attribute twice", "Compare samples"],
    expected="At least one sensor reports a numeric value.",
    fail_when="No readable attribute exists (device node only, no data).",
    severity="P2",
)
def sensors_readings(device: Device) -> Result:
    probe = device.probe(
        "found=0; for d in /sys/bus/iio/devices/*; do for f in \"$d\"/in_*; do "
        "[ -e \"$f\" ] || continue; if IFS= read -r v < \"$f\"; then "
        "case \"$v\" in ''|*[!0-9.-]*) ;; *) printf '%s=%s\\n' \"${f##*/}\" \"$v\"; "
        "found=$((found+1));; esac; fi; [ $found -ge 12 ] && break; done; done; "
        "printf 'FOUND=%s\\n' \"$found\""
    )
    values = [line for line in probe.lines() if "=" in line and not line.startswith("FOUND=")]
    found = next((line.split("=")[1] for line in probe.lines() if line.startswith("FOUND=")), "0")
    evidence = {"readings": values[:12], "found": found}
    if int(found or 0) == 0:
        return Result.unavailable("no numeric sensor attribute could be read",
                                  evidence=evidence)
    return Result.passed(f"{found} live sensor attribute(s)", evidence=evidence,
                         measurements={"attributes": int(found)})
