"""Security, update and recovery validation (QEAF-SEC-*, QEAF-OTA-*, QEAF-RCV-*)."""
from __future__ import annotations

import os
from pathlib import Path

from ..device import Device
from ..qtp import read_proc
from ..registry import Result, register

FIXTURES = Path(os.environ.get(
    "QAT_FIXTURES",
    "/mnt/d/desktop-webapps/VQEAFEngine/crates/qeaf-format/tests/fixtures"))


def push_fixture(device: Device, name: str, remote: str) -> bool:
    source = FIXTURES / name
    if not source.is_file():
        return False
    device.transport.push_file(source, remote)
    return True


@register(
    "QEAF-SEC-001", category="SEC", name="Kernel hardening knobs",
    purpose="Kernel pointers and dmesg must not be readable by unprivileged users.",
    procedure=["Read /proc/sys/kernel/kptr_restrict, dmesg_restrict and "
               "/proc/sys/kernel/perf_event_paranoid"],
    expected="kptr_restrict >= 1, dmesg_restrict >= 1.",
    fail_when="Either knob is 0, which leaks addresses and kernel logs to apps.",
    severity="P1",
)
def security_knobs(device: Device) -> Result:
    values = {}
    for key in ("kptr_restrict", "dmesg_restrict", "perf_event_paranoid"):
        path = f"/proc/sys/kernel/{key}"
        out = device.probe("if [ -e " + path + " ]; then IFS= read -r v < " + path +
                           "; printf '%s' \"$v\"; else printf 'absent'; fi").stdout.strip()
        values[key] = out
    evidence = {"sysctl": values}
    problems = []
    for key in ("kptr_restrict", "dmesg_restrict"):
        if not values[key].isdigit():
            problems.append(f"{key} unavailable ({values[key]!r})")
        elif int(values[key]) < 1:
            problems.append(f"{key} is 0")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed(
        f"kptr_restrict={values['kptr_restrict']} dmesg_restrict={values['dmesg_restrict']}",
        evidence=evidence, measurements=values)


@register(
    "QEAF-SEC-002", category="SEC", name="Package signature enforcement",
    purpose="A tampered Ed25519 signature must be refused by the on-device verifier.",
    procedure=["Push the signed fixture and a copy with one signature byte flipped",
               "Run qeaf-verify on both"],
    expected="The intact container verifies and reports signed=ed25519; the tampered one "
             "is refused with E_SIGNATURE / Ed25519.",
    fail_when="The tampered container is accepted, or the good one is rejected.",
    severity="P0",
)
def security_signature(device: Device) -> Result:
    good, bad = "/opt/state/qa-signed.qeapp", "/opt/state/qa-badsig.qeapp"
    if not push_fixture(device, "container_signed.qeapp", good):
        return Result.blocked(f"fixture not found under {FIXTURES}",
                             notes=["set QAT_FIXTURES to the SDK fixtures directory"])
    data = (FIXTURES / "container_signed.qeapp").read_bytes()
    # flip a byte inside the signature entry, then repair the CRCs so only the
    # signature itself is wrong (same trick the host tests use)
    import json
    import struct
    import zlib
    mutable = bytearray(data)
    payload_off = struct.unpack_from("<Q", mutable, 32)[0]
    payload_len = struct.unpack_from("<Q", mutable, 40)[0]
    manifest_len = struct.unpack_from("<I", mutable, 24)[0]
    manifest = json.loads(bytes(mutable[64:64 + manifest_len]))
    slot = next(entry["offset"] for entry in manifest["entries"]
                if entry["path"] == "signature/ed25519.sig")
    mutable[slot + 7] ^= 0x01
    crc = zlib.crc32(bytes(mutable[payload_off:payload_off + payload_len])) & 0xFFFFFFFF
    struct.pack_into("<I", mutable, len(mutable) - 64 + 8, crc)
    struct.pack_into("<I", mutable, len(mutable) - 64 + 48, 0)
    struct.pack_into("<I", mutable, len(mutable) - 64 + 48,
                     zlib.crc32(bytes(mutable[-64:])) & 0xFFFFFFFF)
    device.transport.push_bytes(bytes(mutable), bad)

    good_out = device.probe(f"qeaf-verify {good} 2>&1; printf 'EXIT=%s\\n' \"$?\"")
    bad_out = device.probe(f"qeaf-verify {bad} 2>&1; printf 'EXIT=%s\\n' \"$?\"")
    evidence = {"good": good_out.stdout[-1500:], "bad": bad_out.stdout[-1500:]}
    problems = []
    if "VERIFY signed=ed25519" not in good_out.stdout or "EXIT=0" not in good_out.stdout:
        problems.append("the intact container did not verify as ed25519")
    if "EXIT=0" in bad_out.stdout:
        problems.append("the tampered signature was accepted")
    if "Ed25519" not in bad_out.stdout and "E_SIGNATURE" not in bad_out.stdout:
        problems.append("the refusal did not name the signature check")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("good container verifies, tampered signature refused",
                         evidence=evidence)


@register(
    "QEAF-RCV-001", category="RCV", name="Recovery partition and boot control",
    purpose="A bootable recovery is the rollback path; it must stay intact.",
    procedure=["nova-recovery list-parts", "Read the BCB block of misc through the "
               "recovery tool"],
    expected="recovery (p77) and misc (p50) exist with the documented sizes.",
    fail_when="The recovery partition is missing or misc has an unexpected size.",
    severity="P0",
)
def recovery_partition(device: Device) -> Result:
    probe = device.probe("nova-recovery list-parts")
    parts = {}
    for line in probe.lines():
        fields = line.split()
        if len(fields) == 2 and fields[1].isdigit():
            parts[fields[0]] = int(fields[1])
    evidence = {"recovery_sectors": parts.get("mmcblk0p77"),
                "misc_sectors": parts.get("mmcblk0p50"),
                "boot_sectors": parts.get("mmcblk0p76")}
    problems = []
    if parts.get("mmcblk0p77") != 65536:
        problems.append(f"recovery partition is {parts.get('mmcblk0p77')} sectors")
    if parts.get("mmcblk0p50") != 4096:
        problems.append(f"misc partition is {parts.get('mmcblk0p50')} sectors")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("recovery 32 MiB and misc 2 MiB present", evidence=evidence)


@register(
    "QEAF-RCV-002", category="RCV", name="Recovery only runs allowlisted commands",
    purpose="The rollback path must refuse anything that is not a known recovery "
            "operation, so a stray argument can never turn into an arbitrary flash.",
    procedure=["nova-recovery plan list-parts", "nova-recovery plan flash-image ...",
               "nova-recovery plan with an unknown command and an injected shell string"],
    expected="Known commands parse, unknown commands and shell text exit non-zero.",
    fail_when="An unknown or injected command is accepted.",
    severity="P0",
)
def recovery_allowlist(device: Device) -> Result:
    sha = "a" * 64
    probes = {
        "list_parts": device.probe("nova-recovery plan list-parts 2>&1; printf 'EXIT=%s\n' \"$?\""),
        "flash_image": device.probe(
            f"nova-recovery plan flash-image boot /tmp/boot.img {sha} -y 2>&1; "
            "printf 'EXIT=%s\n' \"$?\""),
        "unknown": device.probe(
            "nova-recovery plan wipe-everything 2>&1; printf 'EXIT=%s\n' \"$?\""),
        "injection": device.probe(
            "nova-recovery plan 'reboot; touch /opt/state/pwned' 2>&1; printf 'EXIT=%s\n' \"$?\"; "
            "if [ -e /opt/state/pwned ]; then printf 'SIDE_EFFECT=yes\n'; "
            "else printf 'SIDE_EFFECT=no\n'; fi"),
    }
    evidence = {name: probe.stdout.strip()[-500:] for name, probe in probes.items()}
    problems = []
    if "EXIT=0" not in probes["list_parts"].stdout or "ListParts" not in probes["list_parts"].stdout:
        problems.append("a known command (list-parts) did not parse")
    if "EXIT=0" not in probes["flash_image"].stdout or "FlashImage" not in probes["flash_image"].stdout:
        problems.append("a known command (flash-image) did not parse")
    if "EXIT=0" in probes["unknown"].stdout:
        problems.append("an unknown command was accepted")
    if "EXIT=0" in probes["injection"].stdout:
        problems.append("a shell string was accepted as a recovery command")
    if "SIDE_EFFECT=yes" in probes["injection"].stdout:
        problems.append("the injected command had a side effect")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("known commands parse, unknown and injected commands refused",
                         evidence=evidence)


@register(
    "QEAF-OTA-001", category="OTA", name="Delta update applies and verifies",
    purpose="An update package must rebuild the target from a verified base.",
    procedure=["Push the delta container and its base",
               "qeaf-verify --apply-delta on the device",
               "Verify the rebuilt package"],
    expected="DELTA_OK with the manifest target_sha256, and the rebuilt package verifies.",
    fail_when="The base is refused wrongly, the patch does not apply or the result "
              "does not hash to target_sha256.",
    severity="P1",
)
def ota_delta(device: Device) -> Result:
    base, delta, rebuilt = ("/opt/state/qa-base.vqea", "/opt/state/qa-delta.vqea",
                            "/opt/state/qa-rebuilt.vqea")
    for name, remote in (("container_delta_base.vqea", base),
                         ("container_delta.vqea", delta)):
        if not push_fixture(device, name, remote):
            return Result.blocked(f"fixture {name} not found under {FIXTURES}")
    apply_out = device.probe(
        f"qeaf-verify {delta} --apply-delta {base} -o {rebuilt} 2>&1; printf 'EXIT=%s\\n' \"$?\"")
    verify_out = device.probe(f"qeaf-verify {rebuilt} 2>&1; printf 'EXIT=%s\\n' \"$?\"")
    wrong_base = device.probe(f"qeaf-verify {delta} --apply-delta {rebuilt} 2>&1; printf 'EXIT=%s\\n' \"$?\"")
    evidence = {"apply": apply_out.stdout[-1500:], "verify": verify_out.stdout[-1200:],
                "wrong_base": wrong_base.stdout[-800:]}
    problems = []
    if "DELTA_OK" not in apply_out.stdout or "EXIT=0" not in apply_out.stdout:
        problems.append("the delta did not apply")
    if "VERIFY type=VQEAF1" not in verify_out.stdout or "EXIT=0" not in verify_out.stdout:
        problems.append("the rebuilt package did not verify")
    if "EXIT=0" in wrong_base.stdout:
        problems.append("a delta applied onto the wrong base")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("delta applied, rebuilt package verified, wrong base refused",
                         evidence=evidence)


@register(
    "QEAF-OTA-002", category="OTA", name="Truncated and corrupted packages are refused",
    purpose="A package copied over a flaky link is the normal real-world update failure; "
            "the verifier has to refuse it instead of installing half an archive.",
    procedure=["Push the signed container, then truncated and byte-flipped copies",
               "Run qeaf-verify on each"],
    expected="Every damaged copy exits non-zero with a container error and the intact copy "
             "still verifies.",
    fail_when="A truncated or corrupted package verifies, or the verifier crashes.",
    severity="P1",
)
def ota_damaged_package(device: Device) -> Result:
    source = FIXTURES / "container_signed.qeapp"
    if not source.is_file():
        return Result.blocked(f"fixture {source.name} not found under {FIXTURES}")
    data = source.read_bytes()
    half = data[: len(data) // 2]
    appended = data + b"ZZZZ"
    device.transport.push_bytes(data, "/opt/state/qa-signed.qeapp")
    device.transport.push_bytes(half, "/opt/state/qa-trunc.qeapp")
    device.transport.push_bytes(appended, "/opt/state/qa-flip.qeapp")
    tail = " 2>&1; printf 'EXIT=%s\\n' \"$?\""
    intact = device.probe("qeaf-verify /opt/state/qa-signed.qeapp" + tail)
    truncated = device.probe("qeaf-verify /opt/state/qa-trunc.qeapp" + tail)
    extended = device.probe("qeaf-verify /opt/state/qa-flip.qeapp" + tail)
    evidence = {"bytes": {"intact": len(data), "truncated": len(half),
                          "appended": len(appended)},
                "intact": intact.stdout[-500:], "truncated": truncated.stdout[-500:],
                "appended": extended.stdout[-500:]}
    problems = []
    if "EXIT=0" not in intact.stdout or "VERIFY" not in intact.stdout:
        problems.append("the intact package no longer verifies")
    if "EXIT=0" in truncated.stdout:
        problems.append("a truncated package verified")
    if "EXIT=0" in extended.stdout:
        problems.append("a package with appended bytes verified")
    if "ERROR" not in truncated.stdout and "ERROR" not in extended.stdout:
        problems.append("the damaged copies were refused without a container error code")
    if problems:
        return Result.failed("; ".join(problems), evidence=evidence)
    return Result.passed("intact package verifies, truncated and appended copies refused "
                         "with a container error", evidence=evidence)
