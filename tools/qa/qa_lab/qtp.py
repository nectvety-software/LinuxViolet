"""QEAF Test Protocol (QTP) helpers.

The device reaches the lab over one of two transports (SSH today, serial or a
QEMU console later). Whatever the transport, a probe is a *request* with an id
and a body, and the answer is a JSON object the host parses and stores as
evidence.

Two request kinds are used:

``shell``
    A POSIX shell snippet evaluated by the device's ``/bin/sh``. The QEAF native
    image ships no coreutils, so snippets stick to shell builtins (``read``,
    ``printf``, ``[``, globbing) and to the system binaries (``nova-hw``,
    ``nova-drives``, ``qeaf-*``).

``json``
    A request to a device-side JSON service. ``nova-drives serve`` is the first
    of those: line-oriented JSON in, JSON out, no shell involved.

A probe result keeps the rawness of what came back (``stdout``, ``stderr``,
``exit``) so a report can always show the original evidence next to the parsed
view.
"""
from __future__ import annotations

import json
import shlex
from dataclasses import dataclass, field
from typing import Any


class QtpError(RuntimeError):
    """The device could not be asked, or the answer was not usable."""


@dataclass
class ProbeResult:
    request_id: str
    kind: str
    command: str
    exit_code: int
    stdout: str
    stderr: str
    duration_ms: int
    parsed: dict[str, Any] = field(default_factory=dict)

    @property
    def ok(self) -> bool:
        return self.exit_code == 0

    def lines(self) -> list[str]:
        return [line for line in self.stdout.splitlines() if line.strip()]

    def kv(self, sep: str = "=") -> dict[str, str]:
        """Parse ``key=value`` lines, the format nova-hw prints."""
        out: dict[str, str] = {}
        for line in self.lines():
            if sep not in line:
                continue
            key, _, value = line.partition(sep)
            out[key.strip()] = value.strip()
        return out

    def as_evidence(self, limit: int = 4000) -> dict[str, Any]:
        return {
            "request_id": self.request_id,
            "kind": self.kind,
            "command": self.command,
            "exit_code": self.exit_code,
            "duration_ms": self.duration_ms,
            "stdout": self.stdout[:limit],
            "stderr": self.stderr[:limit],
            "parsed": self.parsed,
        }


def nova_hw(*args: str) -> str:
    """A ``nova-hw`` request (hardware control + status)."""
    return " ".join(["nova-hw", *(shlex.quote(a) for a in args)])


def nova_drives(*args: str) -> str:
    """A ``nova-drives --json`` request (driver census and models)."""
    return " ".join(["nova-drives", "--json", *(shlex.quote(a) for a in args)])


def read_proc(path: str) -> str:
    """Read a ``/proc`` or ``/sys`` file using only shell builtins."""
    quoted = shlex.quote(path)
    return "while IFS= read -r line || [ -n \"$line\" ]; do printf '%s\\n' \"$line\"; done < " + quoted


def keyed_files(pattern: str, key: str) -> str:
    """Print ``name=content`` for every file matching a glob (ids, comm, ...)."""
    return (
        "for f in " + pattern + "; do "
        "name=${f%/*}; name=${name##*/}; "
        "if IFS= read -r line < \"$f\"; then printf '%s=%s\\n' \"$name\" \"$line\"; fi; "
        "done"
    )


def nova_drives_request(command: str, **arguments: Any) -> str:
    """One line of the ``nova-drives serve`` JSON protocol."""
    payload = {"command": command}
    payload.update(arguments)
    return json.dumps(payload, separators=(",", ":"))
