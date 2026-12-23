"""Result database and report generation.

A run is one row in ``runs``; every test case execution is one row in
``results`` with the build id, device id, status, measurements and the evidence
JSON on disk. Reports are generated from the database, not from memory, so a
report can always be reproduced for an old run.
"""
from __future__ import annotations

import csv
import html
import json
import sqlite3
import time
import uuid
from pathlib import Path
from typing import Any

SCHEMA = """
CREATE TABLE IF NOT EXISTS runs (
    run_id TEXT PRIMARY KEY,
    started_at TEXT NOT NULL,
    finished_at TEXT,
    device_id TEXT,
    device_json TEXT,
    build_id TEXT,
    kernel TEXT,
    branch TEXT,
    git_commit TEXT,
    transport TEXT,
    summary_json TEXT
);
CREATE TABLE IF NOT EXISTS results (
    run_id TEXT NOT NULL,
    test_id TEXT NOT NULL,
    category TEXT NOT NULL,
    name TEXT NOT NULL,
    status TEXT NOT NULL,
    severity TEXT NOT NULL,
    duration_ms INTEGER NOT NULL,
    summary TEXT,
    evidence_path TEXT,
    measurements_json TEXT,
    notes_json TEXT,
    attempt INTEGER NOT NULL DEFAULT 1,
    PRIMARY KEY (run_id, test_id)
);
CREATE TABLE IF NOT EXISTS telemetry (
    run_id TEXT NOT NULL,
    taken_at TEXT NOT NULL,
    sample_json TEXT
);
CREATE TABLE IF NOT EXISTS events (
    event_id TEXT PRIMARY KEY,
    run_id TEXT NOT NULL,
    taken_at TEXT NOT NULL,
    device_id TEXT,
    build_id TEXT,
    test_id TEXT,
    component TEXT,
    kind TEXT NOT NULL,
    severity TEXT,
    detail_json TEXT
);
CREATE TABLE IF NOT EXISTS devices (
    device_id TEXT PRIMARY KEY,
    seen_at TEXT NOT NULL,
    codename TEXT,
    model TEXT,
    soc TEXT,
    ram_kb INTEGER,
    storage_mb INTEGER,
    build_id TEXT,
    kernel TEXT,
    os_version TEXT,
    inventory_json TEXT
);
"""


class ResultStore:
    def __init__(self, path: Path | str):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(self.path)
        self.db.executescript(SCHEMA)
        self.db.commit()

    def start_run(self, run_id: str, device: dict[str, Any], build_id: str,
                  kernel: str, transport: str, branch: str = "",
                  git_commit: str = "") -> None:
        self.db.execute(
            "INSERT OR REPLACE INTO runs (run_id, started_at, device_id, device_json,"
            " build_id, kernel, branch, git_commit, transport) VALUES (?,?,?,?,?,?,?,?,?)",
            (run_id, time.strftime("%Y-%m-%dT%H:%M:%S%z"), device.get("device_id"),
             json.dumps(device, sort_keys=True), build_id, kernel, branch, git_commit,
             transport),
        )
        self.db.commit()

    def finish_run(self, run_id: str, summary: dict[str, Any]) -> None:
        self.db.execute(
            "UPDATE runs SET finished_at=?, summary_json=? WHERE run_id=?",
            (time.strftime("%Y-%m-%dT%H:%M:%S%z"), json.dumps(summary, sort_keys=True), run_id),
        )
        self.db.commit()

    def add_result(self, run_id: str, case: Any, result: Any, duration_ms: int,
                   evidence_path: str, attempt: int = 1) -> None:
        self.db.execute(
            "INSERT OR REPLACE INTO results (run_id, test_id, category, name, status,"
            " severity, duration_ms, summary, evidence_path, measurements_json,"
            " notes_json, attempt) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            (run_id, case.id, case.category, case.name, result.status, case.severity,
             duration_ms, result.summary, evidence_path,
             json.dumps(result.measurements, sort_keys=True),
             json.dumps(result.notes, sort_keys=True), attempt),
        )
        self.db.commit()

    def add_event(self, run_id: str, *, kind: str, device_id: str, build_id: str,
                  test_id: str = "", component: str = "", severity: str = "",
                  detail: dict[str, Any] | None = None) -> dict[str, Any]:
        event = {
            "event_id": f"{run_id}-{uuid.uuid4().hex[:8]}",
            "run_id": run_id,
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "device_id": device_id,
            "build_id": build_id,
            "test_id": test_id,
            "component": component,
            "kind": kind,
            "severity": severity,
            "detail": detail or {},
        }
        self.db.execute(
            "INSERT OR REPLACE INTO events (event_id, run_id, taken_at, device_id, build_id,"
            " test_id, component, kind, severity, detail_json) VALUES (?,?,?,?,?,?,?,?,?,?)",
            (event["event_id"], run_id, event["timestamp"], device_id, build_id, test_id,
             component, kind, severity, json.dumps(event["detail"], sort_keys=True)),
        )
        self.db.commit()
        return event

    def events(self, run_id: str) -> list[dict[str, Any]]:
        cursor = self.db.execute(
            "SELECT event_id, taken_at, device_id, build_id, test_id, component, kind,"
            " severity, detail_json FROM events WHERE run_id=? ORDER BY taken_at, event_id",
            (run_id,))
        return [
            {"event_id": row[0], "timestamp": row[1], "device_id": row[2], "build_id": row[3],
             "test_id": row[4], "component": row[5], "kind": row[6], "severity": row[7],
             "detail": json.loads(row[8] or "{}")}
            for row in cursor
        ]

    def add_device(self, device: dict[str, Any]) -> None:
        self.db.execute(
            "INSERT OR REPLACE INTO devices (device_id, seen_at, codename, model, soc,"
            " ram_kb, storage_mb, build_id, kernel, os_version, inventory_json)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?)",
            (device.get("device_id"), time.strftime("%Y-%m-%dT%H:%M:%S%z"),
             device.get("codename"), device.get("model"), device.get("soc"),
             device.get("ram_kb"), device.get("storage_mb"), device.get("build_id"),
             device.get("kernel"), device.get("os_version"),
             json.dumps(device, sort_keys=True)),
        )
        self.db.commit()

    def devices(self) -> list[dict[str, Any]]:
        cursor = self.db.execute(
            "SELECT device_id, seen_at, codename, model, soc, ram_kb, storage_mb, build_id,"
            " kernel, os_version FROM devices ORDER BY seen_at DESC")
        return [
            {"device_id": row[0], "seen_at": row[1], "codename": row[2], "model": row[3],
             "soc": row[4], "ram_kb": row[5], "storage_mb": row[6], "build_id": row[7],
             "kernel": row[8], "os_version": row[9]}
            for row in cursor
        ]

    def add_telemetry(self, run_id: str, sample: dict[str, Any]) -> None:
        self.db.execute(
            "INSERT INTO telemetry (run_id, taken_at, sample_json) VALUES (?,?,?)",
            (run_id, time.strftime("%Y-%m-%dT%H:%M:%S%z"), json.dumps(sample, sort_keys=True)),
        )
        self.db.commit()

    def results(self, run_id: str) -> list[dict[str, Any]]:
        cursor = self.db.execute(
            "SELECT test_id, category, name, status, severity, duration_ms, summary,"
            " evidence_path, measurements_json, notes_json FROM results WHERE run_id=?"
            " ORDER BY test_id", (run_id,))
        rows = []
        for row in cursor:
            rows.append({
                "test_id": row[0], "category": row[1], "name": row[2],
                "status": row[3], "severity": row[4], "duration_ms": row[5],
                "summary": row[6], "evidence_path": row[7],
                "measurements": json.loads(row[8] or "{}"),
                "notes": json.loads(row[9] or "[]"),
            })
        return rows

    def run(self, run_id: str) -> dict[str, Any] | None:
        cursor = self.db.execute(
            "SELECT run_id, started_at, finished_at, device_json, build_id, kernel,"
            " branch, git_commit, transport, summary_json FROM runs WHERE run_id=?",
            (run_id,))
        row = cursor.fetchone()
        if row is None:
            return None
        return {
            "run_id": row[0], "started_at": row[1], "finished_at": row[2],
            "device": json.loads(row[3] or "{}"), "build_id": row[4], "kernel": row[5],
            "branch": row[6], "git_commit": row[7], "transport": row[8],
            "summary": json.loads(row[9] or "{}"),
        }

    def runs(self, limit: int = 20) -> list[dict[str, Any]]:
        cursor = self.db.execute(
            "SELECT run_id, started_at, device_id, build_id, summary_json FROM runs"
            " ORDER BY started_at DESC LIMIT ?", (limit,))
        return [
            {"run_id": row[0], "started_at": row[1], "device_id": row[2],
             "build_id": row[3], "summary": json.loads(row[4] or "{}")}
            for row in cursor
        ]


STATUS_ORDER = ("PASS", "FAIL", "BLOCKED", "UNAVAILABLE", "UNSUPPORTED", "NOT_RUN")


def _counts(rows: list[dict[str, Any]]) -> dict[str, int]:
    counts = {status: 0 for status in STATUS_ORDER}
    for row in rows:
        counts[row["status"]] = counts.get(row["status"], 0) + 1
    return counts


def write_json_report(run: dict[str, Any], rows: list[dict[str, Any]], path: Path) -> Path:
    payload = {
        "run": run,
        "counts": _counts(rows),
        "results": rows,
    }
    path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return path


def write_csv_report(rows: list[dict[str, Any]], path: Path) -> Path:
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(["test_id", "category", "name", "status", "severity",
                         "duration_ms", "summary"])
        for row in rows:
            writer.writerow([row["test_id"], row["category"], row["name"], row["status"],
                             row["severity"], row["duration_ms"], row["summary"]])
    return path


def write_markdown_report(run: dict[str, Any], rows: list[dict[str, Any]],
                          path: Path, defects: list[dict[str, Any]] | None = None,
                          gate: dict[str, Any] | None = None) -> Path:
    counts = _counts(rows)
    device = run.get("device", {})
    lines = [
        f"# QEAF Test Report — {run['run_id']}",
        "",
        f"- Device: {device.get('model', '?')} (`{device.get('codename', '?')}`), "
        f"{device.get('soc', '?')}",
        f"- Build: `{run.get('build_id', '?')}` kernel `{run.get('kernel', '?')}`",
        f"- Commit: `{run.get('git_commit', '?') or 'n/a'}` on `{run.get('branch', '?') or 'n/a'}`",
        f"- Transport: `{run.get('transport', '?')}`",
        f"- Started: {run.get('started_at', '?')}  Finished: {run.get('finished_at') or '—'}",
        "",
        "## Status",
        "",
        "| Status | Count |",
        "|---|---|",
    ]
    for status in STATUS_ORDER:
        lines.append(f"| {status} | {counts.get(status, 0)} |")
    lines += ["", "## Results", "", "| Test | Category | Status | Severity | ms | Summary |",
              "|---|---|---|---|---|---|"]
    for row in rows:
        lines.append(f"| `{row['test_id']}` | {row['category']} | **{row['status']}** | "
                     f"{row['severity']} | {row['duration_ms']} | {row['summary']} |")
    lines.append("")
    path.write_text("\n".join(lines), encoding="utf-8")
    return path


def write_html_report(run: dict[str, Any], rows: list[dict[str, Any]], path: Path,
                      title: str = "QEAF Quality Dashboard",
                      defects: list[dict[str, Any]] | None = None,
                      gate: dict[str, Any] | None = None) -> Path:
    counts = _counts(rows)
    device = run.get("device", {})
    colours = {"PASS": "#1a7f37", "FAIL": "#b42318", "BLOCKED": "#9a6700",
               "UNAVAILABLE": "#57606a", "UNSUPPORTED": "#6639ba", "NOT_RUN": "#57606a"}
    rows_html = "\n".join(
        "<tr>"
        f"<td><code>{html.escape(row['test_id'])}</code></td>"
        f"<td>{html.escape(row['category'])}</td>"
        f"<td>{html.escape(row['name'])}</td>"
        f"<td style=\"color:{colours.get(row['status'], '#000')};font-weight:600\">"
        f"{html.escape(row['status'])}</td>"
        f"<td>{html.escape(row['severity'])}</td>"
        f"<td>{row['duration_ms']}</td>"
        f"<td>{html.escape(row['summary'])}</td>"
        "</tr>"
        for row in rows
    )
    chips = " ".join(
        f"<span class=\"chip\" style=\"border-color:{colours[status]};color:{colours[status]}\">"
        f"{status} {counts.get(status, 0)}</span>"
        for status in STATUS_ORDER if counts.get(status)
    )
    defects_block = ""
    if defects:
        items = "\n".join(
            f"<tr><td><code>{html.escape(d['defect_id'])}</code></td>"
            f"<td>{html.escape(d['class'])}</td>"
            f"<td><code>{html.escape(d['test_id'])}</code></td>"
            f"<td>{html.escape(d['title'])}</td>"
            f"<td>{html.escape(d['summary'])}</td></tr>"
            for d in defects)
        defects_block = ("<h2>Defects</h2><table><thead><tr><th>Defect</th><th>Class</th>"
                         "<th>Test</th><th>Title</th><th>Observed</th></tr></thead><tbody>"
                         + items + "</tbody></table>")
    gate_block = ""
    if gate:
        colour = "#1a7f37" if gate["decision"] == "READY_FOR_REVIEW" else "#b42318"
        reasons = "".join(f"<li>{html.escape(reason)}</li>" for reason in gate["reasons"])
        gate_block = (f"<h2>Release decision</h2><p style=\"color:{colour};font-weight:700\">"
                      f"{html.escape(gate['decision'])}</p><p class=\"meta\">"
                      f"{html.escape(gate['policy'])}</p>"
                      + (f"<ul>{reasons}</ul>" if reasons else ""))
    document = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>{html.escape(title)}</title>
<style>
body{{font:15px/1.5 -apple-system,Segoe UI,Roboto,sans-serif;margin:32px;color:#1f2328}}
h1{{font-size:24px;margin:0 0 4px}} .meta{{color:#57606a;margin-bottom:18px}}
.chip{{display:inline-block;border:1px solid;border-radius:999px;padding:2px 10px;
margin-right:6px;font-size:13px;font-weight:600}}
table{{border-collapse:collapse;width:100%;margin-top:18px}}
th,td{{text-align:left;padding:7px 10px;border-bottom:1px solid #d8dee4;vertical-align:top}}
th{{background:#f6f8fa;font-size:13px;text-transform:uppercase;letter-spacing:.02em}}
code{{font:13px ui-monospace,SFMono-Regular,Menlo,monospace}}
</style></head><body>
<h1>{html.escape(title)}</h1>
<div class="meta">{html.escape(str(device.get('model','?')))} ({html.escape(str(device.get('codename','?')))}) ·
{html.escape(str(device.get('soc','?')))} · build <code>{html.escape(str(run.get('build_id','?')))}</code> ·
kernel <code>{html.escape(str(run.get('kernel','?')))}</code><br>
run <code>{html.escape(run['run_id'])}</code> · {html.escape(str(run.get('started_at','?')))} ·
transport <code>{html.escape(str(run.get('transport','?')))}</code></div>
<div>{chips}</div>
{gate_block}
<table><thead><tr><th>ID</th><th>Category</th><th>Test</th><th>Status</th><th>Severity</th>
<th>ms</th><th>Summary</th></tr></thead><tbody>
{rows_html}
</tbody></table>
{defects_block}
<p class="meta">Evidence for every row lives next to the report in
<code>artifacts/{html.escape(run['run_id'])}/</code>.</p>
</body></html>
"""
    path.write_text(document, encoding="utf-8")
    return path
