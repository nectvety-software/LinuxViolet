"""Device connection manager.

A lab device is identified by a ``DeviceProfile`` (model, codename, SoC, RAM,
storage, build) and reached through a transport. The first transport is SSH over
the USB link the QEAF recovery/system brings up (192.168.42.1), which is also
what the flash workflow uses; serial and a QEMU console share the same interface
so the lab is not tied to one phone.
"""
from __future__ import annotations

import json
import os
import shlex
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from .qtp import ProbeResult, QtpError


@dataclass
class DeviceProfile:
    device_id: str
    model: str
    codename: str
    soc: str
    ram_kb: int
    storage_mb: int
    build_id: str
    kernel: str
    os_version: str
    bootloader: str = "unknown"
    notes: list[str] = field(default_factory=list)

    def as_dict(self) -> dict[str, Any]:
        return {
            "device_id": self.device_id,
            "model": self.model,
            "codename": self.codename,
            "soc": self.soc,
            "ram_kb": self.ram_kb,
            "storage_mb": self.storage_mb,
            "build_id": self.build_id,
            "kernel": self.kernel,
            "os_version": self.os_version,
            "bootloader": self.bootloader,
            "notes": self.notes,
        }


class SshTransport:
    """Runs snippet requests on the device over SSH.

    The QEAF images carry no coreutils and no sftp server, so file transfer is
    done with ``printf`` chunks instead of ``scp``; that is also what the flash
    workflow had to do.
    """

    def __init__(self, host: str | None = None, user: str | None = None,
                 password: str | None = None, port: int | None = None,
                 timeout: float = 30.0):
        self.host = host or os.environ.get("QAT_DEVICE", "192.168.42.1")
        self.user = user or os.environ.get("QAT_USER", "root")
        self.password = password or os.environ.get("QAT_PASSWORD", "novalinux")
        self.port = int(port or os.environ.get("QAT_SSH_PORT", "22"))
        self.timeout = float(os.environ.get("QAT_TIMEOUT", timeout))
        self._counter = 0

    @property
    def label(self) -> str:
        return f"ssh://{self.user}@{self.host}:{self.port}"

    def _ssh(self, command: str, timeout: float | None = None) -> subprocess.CompletedProcess:
        args = [
            "sshpass", "-p", self.password, "ssh",
            "-o", "StrictHostKeyChecking=no",
            "-o", "UserKnownHostsFile=/dev/null",
            "-o", "LogLevel=ERROR",
            "-o", f"ConnectTimeout=8",
            "-p", str(self.port),
            f"{self.user}@{self.host}",
            command,
        ]
        return subprocess.run(args, capture_output=True, text=True,
                              timeout=timeout or self.timeout)

    def run(self, command: str, *, timeout: float | None = None) -> ProbeResult:
        self._counter += 1
        request_id = f"qtp-{self._counter:04d}"
        started = time.monotonic()
        try:
            finished = self._ssh(command, timeout)
        except subprocess.TimeoutExpired as exc:
            raise QtpError(f"{request_id}: timeout after {timeout or self.timeout}s") from exc
        elapsed = int((time.monotonic() - started) * 1000)
        return ProbeResult(
            request_id=request_id,
            kind="shell",
            command=command,
            exit_code=finished.returncode,
            stdout=finished.stdout or "",
            stderr=finished.stderr or "",
            duration_ms=elapsed,
        )

    def push_bytes(self, data: bytes, remote_path: str, chunk: int = 512) -> None:
        """Copy bytes to the device with printf octal chunks (no sftp, no cat)."""
        for index in range(0, len(data), chunk):
            piece = data[index:index + chunk]
            escaped = "".join("\\%03o" % byte for byte in piece)
            redirect = ">" if index == 0 else ">>"
            result = self._ssh(f"printf %b '{escaped}' {redirect} {shlex.quote(remote_path)}")
            if result.returncode != 0:
                raise QtpError(f"push failed at byte {index}: {result.stderr.strip()}")

    def push_file(self, local: Path, remote_path: str) -> None:
        self.push_bytes(Path(local).read_bytes(), remote_path)

    def alive(self) -> bool:
        try:
            return self.run("printf alive", timeout=12).stdout.strip() == "alive"
        except (QtpError, subprocess.SubprocessError):
            return False


class Device:
    """One lab device: transport plus the probes the suites ask for."""

    def __init__(self, transport: SshTransport, profile: DeviceProfile | None = None):
        self.transport = transport
        self.profile = profile
        self.artifacts: list[str] = []

    @property
    def label(self) -> str:
        return self.transport.label

    def probe(self, snippet: str, *, timeout: float | None = None) -> ProbeResult:
        return self.transport.run(snippet, timeout=timeout)

    def status(self) -> dict[str, str]:
        """``nova-hw status`` as a flat key/value map."""
        return self.probe("nova-hw status").kv()

    def section(self, name: str) -> dict[str, str]:
        """One ``nova-hw`` report section, e.g. ``cpu``, ``gpu``, ``thermal``."""
        result = self.probe(f"nova-hw {shlex.quote(name)}")
        return result.kv()

    def drives(self, *args: str) -> dict[str, Any]:
        """A ``nova-drives --json`` answer as parsed JSON."""
        command = " ".join(["nova-drives", "--json", *(shlex.quote(a) for a in args)])
        result = self.probe(command)
        try:
            return json.loads(result.stdout)
        except json.JSONDecodeError as exc:
            raise QtpError(f"nova-drives {' '.join(args)}: not JSON ({exc})") from exc

    def detect_profile(self) -> DeviceProfile:
        status = self.status()
        cpuinfo = self.probe(
            "while IFS= read -r line; do case \"$line\" in Hardware*) printf '%s\\n' \"$line\";; esac; done < /proc/cpuinfo"
        ).stdout
        meminfo = self.probe(
            "while IFS= read -r line; do case \"$line\" in MemTotal*) printf '%s\\n' \"$line\";; esac; done < /proc/meminfo"
        ).stdout
        kernel = self.probe("read k v r < /proc/version; printf '%s\\n' \"$k $v $r\"").stdout.strip()
        ram_kb = 0
        if "MemTotal:" in meminfo:
            parts = meminfo.split()
            if len(parts) >= 2 and parts[1].isdigit():
                ram_kb = int(parts[1])
        storage_mb = 0
        for key, value in status.items():
            if key.startswith("blk.mmcblk0p") and key.count("p") == 1:
                continue
            if key == "blk.mmcblk0" and value.endswith("MB"):
                storage_mb = int(value[:-2])
        board = cpuinfo.split(":", 1)[1].strip() if ":" in cpuinfo else "unknown"
        profile = DeviceProfile(
            device_id=os.environ.get("QAT_ID", "violet-01"),
            model="Redmi Note 7 Pro",
            codename=os.environ.get("QAT_CODENAME", "violet"),
            soc=board,
            ram_kb=ram_kb,
            storage_mb=storage_mb,
            build_id=os.environ.get("QAT_BUILD", "unknown"),
            kernel=kernel,
            os_version=os.environ.get("QAT_OS", "nova-native"),
            notes=[],
        )
        self.profile = profile
        return profile


def open_device(kind: str = "ssh", **kwargs: Any) -> Device:
    if kind == "ssh":
        return Device(SshTransport(**kwargs))
    raise QtpError(f"transport {kind!r} is not implemented yet")
