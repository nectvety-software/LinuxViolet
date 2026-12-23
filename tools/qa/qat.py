#!/usr/bin/env python3
"""``qat`` — the QEAF Device Test Lab controller.

    ./tools/qa/qat.py devices                 what the lab can reach
    ./tools/qa/qat.py list [--category BOOT]  the registered test cases
    ./tools/qa/qat.py run [--category XPU] [--id QEAF-BOOT-001] [--tag soak]
    ./tools/qa/qat.py run --seed 42 --sample 0.5    randomized pass (seed is stored)
    ./tools/qa/qat.py runs [--limit 10]       previous runs from the database
    ./tools/qa/qat.py report [--run RUN_ID]   regenerate the reports
    ./tools/qa/qat.py defects [--run RUN_ID]  the defect register and the release gate
    ./tools/qa/qat.py events [--run RUN_ID]   the telemetry event stream
    ./tools/qa/qat.py inventory               every device the lab has seen
    ./tools/qa/qat.py endurance --minutes 30  a long profile with thermal/battery stop

The controller talks to the device over SSH (USB link 192.168.42.1) and stores
every result with its evidence under ``tools/qa/artifacts/<run>/``. A PASS is
refused when no evidence was captured.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from qa_lab import registry, runner  # noqa: E402
from qa_lab import suites  # noqa: E402,F401  (import registers the cases)
from qa_lab.device import open_device  # noqa: E402
from qa_lab.report import (ResultStore, write_csv_report, write_html_report,  # noqa: E402
                           write_json_report, write_markdown_report)
from qa_lab.qtp import QtpError  # noqa: E402

DB_PATH = HERE / "results" / "qeaf-qa.sqlite3"


def cmd_devices(args: argparse.Namespace) -> int:
    try:
        device = open_device(args.transport)
    except QtpError as exc:
        print(f"ERROR {exc}")
        return 1
    if not device.transport.alive():
        print(f"ERROR device {device.label} is not reachable")
        return 1
    profile = device.detect_profile()
    print(json.dumps(profile.as_dict(), indent=2, sort_keys=True))
    return 0


def cmd_list(args: argparse.Namespace) -> int:
    cases = registry.select(category=args.category, ids=args.id, tags=args.tag)
    for case in cases:
        print(f"{case.id:<16} {case.category:<4} {case.severity}  {case.name}")
    print(f"\n{len(cases)} test case(s)")
    return 0


def cmd_run(args: argparse.Namespace) -> int:
    try:
        summary = runner.run_suite(category=args.category, ids=args.id, tags=args.tag,
                                   device=args.transport, dry_run=args.dry_run,
                                   seed=args.seed, sample=args.sample)
    except QtpError as exc:
        print(f"ERROR {exc}")
        return 2
    if args.dry_run:
        print(json.dumps(summary, indent=2))
        return 0
    counts = summary.get("counts", {})
    print()
    print(f"run {summary['run_id']}: " + ", ".join(f"{key} {value}"
                                                  for key, value in sorted(counts.items())))
    reports = summary.get("reports", {})
    for name, path in reports.items():
        print(f"  {name:<9} {path}")
    gate = summary.get("gate") or {}
    for defect in summary.get("defects", []):
        print(f"  defect {defect['defect_id']} {defect['class']} {defect['test_id']}: "
              f"{defect['title']}")
    if gate:
        print(f"DECISION {gate['decision']}")
        for reason in gate.get("reasons", []):
            print(f"  blocker: {reason}")
    blocking = summary.get("blocking", 0)
    if args.gate and blocking:
        print(f"GATE FAILED: {blocking} blocking result(s)")
        return 1
    print("GATE PASSED" if not blocking else "GATE: blocking results present")
    return 0


def cmd_runs(args: argparse.Namespace) -> int:
    store = ResultStore(DB_PATH)
    for run in store.runs(limit=args.limit):
        summary = run["summary"]
        counts = summary.get("counts", {})
        joined = ", ".join(f"{key} {value}" for key, value in sorted(counts.items()))
        print(f"{run['run_id']}  {run['started_at']}  {run['device_id']}  {joined}")
    return 0


def latest_run(store: ResultStore, run_id: str | None) -> str | None:
    if run_id:
        return run_id
    runs = store.runs(limit=1)
    return runs[0]["run_id"] if runs else None


def cmd_defects(args: argparse.Namespace) -> int:
    from qa_lab import defects as defect_registry

    store = ResultStore(DB_PATH)
    run_id = latest_run(store, args.run)
    if run_id is None:
        print("ERROR no runs in the database")
        return 1
    rows = store.results(run_id)
    registered = defect_registry.from_results(run_id, rows)
    gate = defect_registry.gate(run_id, rows, registered)
    print(json.dumps({"run_id": run_id, "gate": gate,
                      "defects": [defect.as_dict() for defect in registered]},
                     indent=2, sort_keys=True))
    return 0 if gate["decision"] == "READY_FOR_REVIEW" else 1


def cmd_events(args: argparse.Namespace) -> int:
    store = ResultStore(DB_PATH)
    run_id = latest_run(store, args.run)
    if run_id is None:
        print("ERROR no runs in the database")
        return 1
    for event in store.events(run_id):
        print(f"{event['timestamp']} {event['kind']:<14} {event['severity']:<7} "
              f"{event['test_id'] or '-':<16} {json.dumps(event['detail'], sort_keys=True)[:110]}")
    return 0


def cmd_inventory(args: argparse.Namespace) -> int:
    store = ResultStore(DB_PATH)
    devices = store.devices()
    if not devices:
        print("no device recorded yet; run a suite first")
        return 1
    for device in devices:
        print(f"{device['device_id']:<12} {device['codename'] or '?':<8} "
              f"{device['soc'] or '?':<28} ram={device['ram_kb'] or 0} kB "
              f"storage={device['storage_mb'] or 0} MB build={device['build_id'] or '?'}")
        print(f"  last seen {device['seen_at']}  os={device['os_version'] or '?'}  "
              f"kernel={device['kernel'] or '?'}")
    return 0


def cmd_endurance(args: argparse.Namespace) -> int:
    from qa_lab import endurance
    from qa_lab.device import open_device as open_transport
    from qa_lab.telemetry import snapshot

    try:
        device = open_transport(args.transport)
    except QtpError as exc:
        print(f"ERROR {exc}")
        return 2
    if not device.transport.alive():
        print(f"ERROR device {device.label} is not reachable")
        return 2
    profile = device.detect_profile()
    store = ResultStore(DB_PATH)
    run_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:6]
    device_info = profile.as_dict()
    device_info["transport"] = device.label
    store.start_run(run_id, device_info, device_info.get("build_id") or "unknown",
                    profile.kernel, device.label)
    store.add_device(device_info)
    telemetry = [snapshot(device)]
    store.add_telemetry(run_id, telemetry[0])
    store.add_event(run_id, kind="endurance_started", device_id=profile.device_id,
                    build_id=device_info.get("build_id") or "unknown", component="PWR",
                    detail={"minutes": args.minutes, "max_temp_c": args.max_temp})
    print(f"endurance {run_id} on {profile.device_id}: {args.minutes} min, "
          f"{args.interval}s interval, stop above {args.max_temp} C")
    result = endurance.run(device, endurance.Profile(
        minutes=args.minutes, interval=args.interval, max_temp_c=args.max_temp,
        min_battery_pct=args.min_battery))
    payload = result.as_dict()
    telemetry.append(snapshot(device))
    store.add_telemetry(run_id, telemetry[-1])
    store.add_event(run_id, kind="endurance_finished", device_id=profile.device_id,
                    build_id=device_info.get("build_id") or "unknown", component="PWR",
                    severity="INFO" if payload["verdict"] == "PASS" else "ERROR",
                    detail={"verdict": payload["verdict"],
                            "stop_reason": payload["stop_reason"],
                            "summary": payload["summary"]})
    out = HERE / "artifacts" / run_id
    out.mkdir(parents=True, exist_ok=True)
    nl = chr(10)
    (out / "endurance.json").write_text(
        json.dumps(payload, indent=2, sort_keys=True) + nl, encoding="utf-8")
    (out / "telemetry.json").write_text(
        json.dumps(telemetry, indent=2, sort_keys=True) + nl, encoding="utf-8")
    store.finish_run(run_id, {"kind": "endurance", "verdict": payload["verdict"],
                              "stop_reason": payload["stop_reason"],
                              "summary": payload["summary"],
                              "artifacts": str(out)})
    summary = payload["summary"]
    print(f"  samples {summary['samples']}  temp max {summary['temp_max_c']} C  "
          f"battery {summary['battery_start_pct']}% -> {summary['battery_end_pct']}%  "
          f"mem available {summary['mem_available_growth_pct']}%")
    print(f"  stop: {payload['stop_reason']}")
    for problem in payload["problems"]:
        print(f"  problem: {problem}")
    print(f"VERDICT {payload['verdict']}")
    print(f"  json {out / 'endurance.json'}")
    return 0 if payload["verdict"] == "PASS" else 1


def cmd_report(args: argparse.Namespace) -> int:
    from qa_lab import defects as defect_registry

    store = ResultStore(DB_PATH)
    run_id = latest_run(store, args.run)
    if run_id is None:
        print("ERROR no runs in the database")
        return 1
    run = store.run(run_id)
    if run is None:
        print(f"ERROR unknown run {run_id}")
        return 1
    rows = store.results(run_id)
    registered = defect_registry.from_results(run_id, rows)
    defects = [defect.as_dict() for defect in registered]
    gate = defect_registry.gate(run_id, rows, registered)
    out = Path(args.output) if args.output else HERE / "artifacts" / run_id
    out.mkdir(parents=True, exist_ok=True)
    paths = {
        "html": write_html_report(run, rows, out / "report.html", defects=defects, gate=gate),
        "markdown": write_markdown_report(run, rows, out / "report.md", defects=defects,
                                          gate=gate),
        "json": write_json_report(run, rows, out / "report.json"),
        "csv": write_csv_report(rows, out / "report.csv"),
    }
    for name, path in paths.items():
        print(f"{name:<9} {path}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="qat", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--transport", default=os.environ.get("QAT_TRANSPORT", "ssh"),
                        choices=("ssh",), help="device transport (default: ssh)")
    sub = parser.add_subparsers(dest="command", required=True)

    devices = sub.add_parser("devices", help="detect the connected device")
    devices.set_defaults(func=cmd_devices)

    listing = sub.add_parser("list", help="list registered test cases")
    listing.add_argument("--category", action="append")
    listing.add_argument("--id", action="append")
    listing.add_argument("--tag", action="append")
    listing.set_defaults(func=cmd_list)

    run = sub.add_parser("run", help="run a suite and store the results")
    run.add_argument("--category", action="append")
    run.add_argument("--id", action="append")
    run.add_argument("--tag", action="append")
    run.add_argument("--dry-run", action="store_true",
                     help="print the selection without touching the device")
    run.add_argument("--seed", type=int,
                     help="run the selection in a seeded random order (stored with the run)")
    run.add_argument("--sample", type=float, default=1.0,
                     help="with --seed, run only this share of the selection (0 < x <= 1)")
    run.add_argument("--gate", action="store_true",
                     help="exit non-zero when a FAIL/BLOCKED result exists")
    run.set_defaults(func=cmd_run)

    runs = sub.add_parser("runs", help="list previous runs")
    runs.add_argument("--limit", type=int, default=10)
    runs.set_defaults(func=cmd_runs)

    defects = sub.add_parser("defects", help="defect register and release gate")
    defects.add_argument("--run")
    defects.set_defaults(func=cmd_defects)

    events = sub.add_parser("events", help="telemetry event stream of a run")
    events.add_argument("--run")
    events.set_defaults(func=cmd_events)

    endurance = sub.add_parser("endurance", help="long profile with stop conditions")
    endurance.add_argument("--minutes", type=float, default=10.0)
    endurance.add_argument("--interval", type=float, default=10.0)
    endurance.add_argument("--max-temp", type=float, default=70.0,
                           help="stop when a measured zone passes this (C)")
    endurance.add_argument("--min-battery", type=int, default=20,
                           help="stop when the battery drops under this share")
    endurance.set_defaults(func=cmd_endurance)

    inventory = sub.add_parser("inventory", help="devices the lab has recorded")
    inventory.set_defaults(func=cmd_inventory)

    report = sub.add_parser("report", help="regenerate reports for a run")
    report.add_argument("--run")
    report.add_argument("--output")
    report.set_defaults(func=cmd_report)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
