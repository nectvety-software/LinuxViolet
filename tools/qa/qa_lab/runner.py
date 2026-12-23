"""Test orchestrator.

Runs registered test cases against a device, enforces timeouts and retries,
writes the evidence for each case next to the run, stores rows in the result
database and hands everything to the report generator.
"""
from __future__ import annotations

import json
import random
import subprocess
import time
import traceback
import uuid
from pathlib import Path
from typing import Any

from . import defects as defect_registry
from . import registry
from .device import Device, open_device
from .qtp import QtpError
from .report import (ResultStore, write_csv_report, write_html_report,
                     write_json_report, write_markdown_report)
from .telemetry import snapshot

ROOT = Path(__file__).resolve().parents[3]
NEWLINE = "\n"


def git_info(repo: Path) -> tuple[str, str]:
    def run(args: list[str]) -> str:
        try:
            return subprocess.run(["git", "-C", str(repo), *args], capture_output=True,
                                  text=True, timeout=30).stdout.strip()
        except (subprocess.SubprocessError, OSError):
            return ""

    return run(["rev-parse", "--short", "HEAD"]), run(["rev-parse", "--abbrev-ref", "HEAD"])


class Session:
    def __init__(self, device_kind: str = "ssh", artifacts_root: Path | None = None,
                 db_path: Path | None = None, seed: int | None = None):
        self.device: Device = open_device(device_kind)
        self.artifacts_root = Path(artifacts_root or ROOT / "tools" / "qa" / "artifacts")
        self.store = ResultStore(db_path or ROOT / "tools" / "qa" / "results" / "qeaf-qa.sqlite3")
        self.run_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:6]
        self.dir = self.artifacts_root / self.run_id
        self.dir.mkdir(parents=True, exist_ok=True)
        self.telemetry: list[dict[str, Any]] = []
        self.events: list[dict[str, Any]] = []
        self.seed = seed
        self.device_id = ""
        self.build_id = ""

    def start(self) -> dict[str, Any]:
        if not self.device.transport.alive():
            raise QtpError(f"device {self.device.label} is not reachable")
        profile = self.device.detect_profile()
        commit, branch = git_info(ROOT)
        device = profile.as_dict()
        device["transport"] = self.device.label
        if not profile.build_id or profile.build_id == "unknown":
            device["build_id"] = f"kernel-{profile.kernel.split()[0] if profile.kernel else 'unknown'}"
        self.store.start_run(self.run_id, device, device["build_id"], profile.kernel,
                             self.device.label, branch, commit)
        self.device_id = device.get("device_id") or "unknown"
        self.build_id = device.get("build_id") or "unknown"
        self.store.add_device(device)
        self.record_event("run_started", component="lab", severity="INFO",
                          detail={"seed": self.seed, "transport": self.device.label,
                                  "kernel": profile.kernel})
        first = snapshot(self.device)
        self.telemetry.append(first)
        self.store.add_telemetry(self.run_id, first)
        (self.dir / "device.json").write_text(json.dumps(device, indent=2, sort_keys=True) + "\n",
                                              encoding="utf-8")
        return device

    def record_event(self, kind: str, *, component: str = "", test_id: str = "",
                     severity: str = "INFO", detail: dict[str, Any] | None = None
                     ) -> dict[str, Any]:
        event = self.store.add_event(self.run_id, kind=kind, device_id=self.device_id,
                                     build_id=self.build_id, test_id=test_id,
                                     component=component, severity=severity,
                                     detail=detail or {})
        self.events.append(event)
        return event

    def run_case(self, case: registry.TestCase) -> dict[str, Any]:
        attempt = 0
        result: registry.Result | None = None
        started = time.monotonic()
        last_error = ""
        while attempt <= case.retries:
            attempt += 1
            try:
                result = case.run(self.device)
                if result.status == registry.FAIL and attempt <= case.retries:
                    continue
                break
            except QtpError as exc:
                last_error = str(exc)
                result = registry.Result.blocked(f"transport failure: {exc}")
                if attempt > case.retries:
                    break
            except Exception as exc:  # noqa: BLE001 - a crashed test is a FAIL, not a crash
                last_error = str(exc)
                result = registry.Result.failed(
                    f"test raised {type(exc).__name__}: {exc}",
                    evidence={"traceback": traceback.format_exc(limit=6)},
                )
                break
        duration_ms = int((time.monotonic() - started) * 1000)
        assert result is not None
        self.record_event(
            "test_finished", test_id=case.id, component=case.category,
            severity={"PASS": "INFO", "UNSUPPORTED": "NOTICE", "UNAVAILABLE": "NOTICE",
                      "BLOCKED": "WARN"}.get(result.status, "ERROR"),
            detail={"status": result.status, "summary": result.summary,
                    "duration_ms": duration_ms, "attempts": attempt},
        )

        if result.status == registry.PASS and not result.evidence:
            result = registry.Result.failed(
                "refusing a PASS without evidence (QA rule: no evidence, no PASS)",
                evidence={"test": case.id},
            )
        evidence_path = self.dir / f"{case.id}.json"
        payload = {
            "test": case.as_dict(),
            "status": result.status,
            "summary": result.summary,
            "measurements": result.measurements,
            "notes": result.notes,
            "evidence": result.evidence,
            "duration_ms": duration_ms,
            "attempts": attempt,
            "error": last_error,
            "device": self.device.profile.as_dict() if self.device.profile else {},
            "run_id": self.run_id,
        }
        evidence_path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n",
                                 encoding="utf-8")
        self.store.add_result(self.run_id, case, result, duration_ms,
                              str(evidence_path.relative_to(ROOT)) if evidence_path.is_relative_to(ROOT) else str(evidence_path),
                              attempt)
        return {
            "test_id": case.id, "category": case.category, "name": case.name,
            "status": result.status, "severity": case.severity,
            "duration_ms": duration_ms, "summary": result.summary,
            "measurements": result.measurements, "notes": result.notes,
            "evidence_path": str(evidence_path),
        }

    def finish(self, rows: list[dict[str, Any]]) -> dict[str, Any]:
        last = snapshot(self.device)
        self.telemetry.append(last)
        self.store.add_telemetry(self.run_id, last)
        counts: dict[str, int] = {}
        for row in rows:
            counts[row["status"]] = counts.get(row["status"], 0) + 1
        summary = {
            "counts": counts,
            "total": len(rows),
            "blocking": sum(counts.get(status, 0) for status in ("FAIL", "BLOCKED")),
            "artifacts": str(self.dir),
        }
        registered = defect_registry.from_results(self.run_id, rows)
        defects = [defect.as_dict() for defect in registered]
        gate = defect_registry.gate(self.run_id, rows, registered)
        for defect in defects:
            self.record_event("defect_opened", test_id=defect["test_id"],
                              component=defect["blocks"], severity=defect["class"],
                              detail={"defect_id": defect["defect_id"],
                                      "title": defect["title"],
                                      "summary": defect["summary"]})
        self.record_event("gate_decision", component="lab",
                          severity="INFO" if gate["decision"] == "READY_FOR_REVIEW"
                          else "ERROR", detail=gate)
        summary["defects"] = defects
        summary["gate"] = gate
        self.store.finish_run(self.run_id, summary)
        run = self.store.run(self.run_id) or {}
        reports = {
            "json": write_json_report(run, rows, self.dir / "report.json"),
            "markdown": write_markdown_report(run, rows, self.dir / "report.md",
                                              defects=defects, gate=gate),
            "html": write_html_report(run, rows, self.dir / "report.html",
                                      defects=defects, gate=gate),
            "csv": write_csv_report(rows, self.dir / "report.csv"),
        }
        (self.dir / "defects.json").write_text(
            json.dumps({"run_id": self.run_id, "gate": gate, "defects": defects},
                       indent=2, sort_keys=True) + NEWLINE, encoding="utf-8")
        (self.dir / "events.jsonl").write_text(
            "".join(json.dumps(event, sort_keys=True) + NEWLINE for event in self.events),
            encoding="utf-8")
        (self.dir / "telemetry.json").write_text(
            json.dumps(self.telemetry, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        summary["reports"] = {name: str(path) for name, path in reports.items()}
        return summary


def order_cases(cases: list[registry.TestCase], seed: int | None,
                sample: float = 1.0) -> tuple[list[registry.TestCase], int | None]:
    """The randomized engine: a seed picks the order and the sample, and the seed
    is stored with the run so a random pass stays reproducible."""
    if seed is None:
        return cases, None
    rng = random.Random(seed)
    ordered = list(cases)
    rng.shuffle(ordered)
    if sample < 1.0:
        keep = max(1, int(round(len(ordered) * sample)))
        ordered = ordered[:keep]
    return ordered, seed


def run_suite(category: str | list[str] | None = None, ids: list[str] | None = None,
              tags: list[str] | None = None, device: str = "ssh",
              dry_run: bool = False, seed: int | None = None,
              sample: float = 1.0) -> dict[str, Any]:
    cases = registry.select(category=category, ids=ids, tags=tags)
    if not cases:
        raise SystemExit("no test cases matched the selection")
    cases, seed = order_cases(cases, seed, sample)
    if dry_run:
        return {"count": len(cases), "seed": seed,
                "cases": [case.as_dict() for case in cases]}
    session = Session(device_kind=device, seed=seed)
    device_info = session.start()
    print(f"run {session.run_id} on {device_info['device_id']} "
          f"({device_info['model']}, {device_info['soc']}) via {session.device.label}"
          + (f" seed={seed}" if seed is not None else ""))
    rows = []
    for case in cases:
        row = session.run_case(case)
        rows.append(row)
        print(f"  {row['test_id']:<16} {row['status']:<12} {row['duration_ms']:>6} ms  "
              f"{row['summary'][:70]}")
    summary = session.finish(rows)
    summary["device"] = device_info
    summary["run_id"] = session.run_id
    return summary
