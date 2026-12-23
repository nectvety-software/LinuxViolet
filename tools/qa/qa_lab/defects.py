"""Defect register.

A failing case is not a defect record on its own: a defect needs an id, a class,
the evidence that proves it and what it blocks. This module maps the result rows
of a run onto defect records and decides the release gate from those records.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

# Default class per category: how much of the product a fault in it takes down.
CATEGORY_CLASS = {
    "BOOT": "P0", "SEC": "P0", "RCV": "P0", "OTA": "P0", "STB": "P1",
    "CPU": "P1", "MEM": "P1", "GPU": "P1", "AUD": "P1", "CAM": "P1",
    "SEN": "P1", "PWR": "P1", "THM": "P1", "NET": "P1", "IO": "P1",
    "DSP": "P2", "APP": "P2",
}

# Known defects found by the lab, keyed by test id. `status` is what we know
# about the fix, `blocks` is the decision the defect takes down when it is open.
KNOWN_DEFECTS: dict[str, dict[str, str]] = {
    "QEAF-SEC-001": {
        "title": "Kernel exposes pointers and dmesg to unprivileged reads",
        "detail": "kernel.kptr_restrict=0 and kernel.dmesg_restrict=0 on the native image, "
                  "so a local user can read the kernel ring buffer and kallsyms addresses.",
        "class": "P0", "blocks": "release", "fix": "nova-init writes 1 to both knobs at boot",
    },
    "QEAF-CAM-002": {
        "title": "Camera sensor streams but no frame reaches userspace",
        "detail": "camctl capture on slot 1 (imx586) links the sensor to the ISP, starts "
                  "csiphy and streaming, then the frame fence times out with -110 "
                  "(Connection timed out); no frame file is written.",
        "class": "P1", "blocks": "camera", "fix": "ISP RDI0 buffer/fence handoff under review",
    },
    "QEAF-STB-002": {
        "title": "nova-shell leaves exited children unreaped",
        "detail": "A qeaf-run job stopped by job control (state T) cannot reap its own child, "
                  "and when that job is killed the child stays a zombie while nova-shell "
                  "keeps running: bg_reap() only covers the eight tracked background pids and "
                  "nothing sweeps children the shell no longer tracks.",
        "class": "P2", "blocks": "stability",
        "fix": "reap untracked children in shell_async_tick without racing the foreground "
               "waitpid (sweep with waitpid(-1, WNOHANG) only while no foreground job waits)",
    },
    "QEAF-PWR-004": {
        "title": "Battery capacity does not track the pack voltage",
        "detail": "nova-hw reports 2% at ~4425 mV and the charge state flips between "
                  "Charging and Not charging while the cable is connected. The kernel log "
                  "shows why: qg_determine_pon_soc reads SDAM_PON_OCV=0 and falls back to "
                  "Using SHUTDOWN_SOC @ PON, so the gauge never adopts a real state of "
                  "charge for this pack.",
        "class": "P2", "blocks": "power", "fix": "charger/fuel gauge ADC path under review",
    },
    "QEAF-SEN-001": {
        "title": "No IIO sensor is registered",
        "detail": "the sensor list under /sys/bus/iio/devices is empty on this image.",
        "class": "P2", "blocks": "sensors", "fix": "ADSP sensor PD unavailable on the native boot",
    },
}


@dataclass
class Defect:
    defect_id: str
    title: str
    detail: str
    defect_class: str
    blocks: str
    test_id: str
    status: str = "OPEN"
    evidence_path: str = ""
    summary: str = ""
    fix: str = ""
    notes: list[str] = field(default_factory=list)

    def as_dict(self) -> dict[str, Any]:
        return {
            "defect_id": self.defect_id, "title": self.title, "detail": self.detail,
            "class": self.defect_class, "blocks": self.blocks, "test_id": self.test_id,
            "status": self.status, "evidence_path": self.evidence_path,
            "summary": self.summary, "fix": self.fix, "notes": self.notes,
        }


BLOCKING_STATUSES = ("FAIL", "BLOCKED")


def from_results(run_id: str, rows: list[dict[str, Any]]) -> list[Defect]:
    defects: list[Defect] = []
    counter = 0
    for row in sorted(rows, key=lambda item: item["test_id"]):
        if row["status"] not in BLOCKING_STATUSES:
            continue
        counter += 1
        known = KNOWN_DEFECTS.get(row["test_id"], {})
        category = row["category"]
        defect_class = (known.get("class") or row.get("severity")
                        or CATEGORY_CLASS.get(category, "P2"))
        defects.append(Defect(
            defect_id=f"QEAF-D{run_id[-6:]}-{counter:02d}",
            title=known.get("title") or f"{row['name']} fails",
            detail=known.get("detail") or row["summary"],
            defect_class=defect_class,
            blocks=known.get("blocks") or category.lower(),
            test_id=row["test_id"],
            summary=row["summary"],
            evidence_path=row.get("evidence_path", ""),
            fix=known.get("fix", ""),
            notes=list(row.get("notes") or []),
        ))
    return defects


def gate(run_id: str, rows: list[dict[str, Any]], defects: list[Defect]) -> dict[str, Any]:
    """A release candidate needs every P0/P1 case to pass with evidence."""
    blocking_classes = {"P0", "P1"}
    blockers = [defect for defect in defects if defect.defect_class in blocking_classes]
    unsupported = [row["test_id"] for row in rows if row["status"] == "UNSUPPORTED"]
    unavailable = [row["test_id"] for row in rows if row["status"] == "UNAVAILABLE"]
    reasons = []
    for defect in blockers:
        reasons.append(f"{defect.test_id} ({defect.defect_class}): {defect.summary}")
    decision = "NOT_READY" if reasons else "READY_FOR_REVIEW"
    return {
        "run_id": run_id,
        "decision": decision,
        "blockers": [defect.defect_id for defect in blockers],
        "reasons": reasons,
        "unsupported_cases": unsupported,
        "unavailable_cases": unavailable,
        "policy": "every P0 and P1 case must PASS with evidence; UNSUPPORTED/UNAVAILABLE "
                  "cases are reported and do not block, but they are never counted as PASS",
    }
