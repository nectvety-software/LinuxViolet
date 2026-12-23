# QEAF Device Test Lab v1.0

The lab validates QEAF OS on real hardware. It is a controller (`qat.py`), a
device manager, an orchestrator, per-category suites, a telemetry stream, a
result database, an automated report writer and a defect register with a release
gate. It does not depend on ADB: the device side of the lab speaks the QEAF Test
Protocol (QTP) over the SSH link the image already brings up.

The one rule everything else follows: **a feature is never PASS because source
code exists or a screen shows something.** A PASS needs evidence captured from
the running device, stored next to the run, and the runner refuses a PASS that
carries none.

```
tools/qa/
  qat.py                    controller CLI
  qa_lab/qtp.py             QEAF Test Protocol: request framing, capture, errors
  qa_lab/device.py          device manager: profile detection, transports
  qa_lab/runner.py          orchestrator: ordering, seeds, retries, evidence, events
  qa_lab/registry.py        case registry and result model
  qa_lab/report.py          result database and report writers
  qa_lab/defects.py         defect register and release gate
  qa_lab/telemetry.py       device snapshot and soak sampler
  qa_lab/suites/            boot compute graphics io media power stability trust
  results/qeaf-qa.sqlite3   run, result, telemetry, event and device tables
  artifacts/<run_id>/       evidence JSON per case, reports, events, defects
```

## Quick start

```sh
# what is connected?
python3 tools/qa/qat.py devices

# the whole lab on the attached phone (USB link 192.168.42.1)
python3 tools/qa/qat.py run --gate

# one category, or a seeded random subset
python3 tools/qa/qat.py run --category BOOT --category SEC
python3 tools/qa/qat.py run --seed 42 --sample 0.25

# afterwards
python3 tools/qa/qat.py runs
python3 tools/qa/qat.py defects
python3 tools/qa/qat.py events
python3 tools/qa/qat.py inventory
python3 tools/qa/qat.py report --run <run_id>

# a long profile with stop conditions (thermal, battery, reboot, memory slope)
python3 tools/qa/qat.py endurance --minutes 30 --interval 15 --max-temp 65
```

Every run writes to `artifacts/<run_id>/`: `report.{html,md,json,csv}`,
`defects.json`, `events.jsonl`, `telemetry.json`, `device.json` and one
`<TEST-ID>.json` per case holding the command output that decided the status.

## QTP — QEAF Test Protocol

A request is one `sh` snippet with a random token; the device echoes the token,
the exit code and the output:

```
<<<QTP id=<token> start>>>
...captured stdout/stderr...
<<<QTP id=<token> end>>> exit=<code>
```

Rules the protocol enforces, because the native image has no coreutils and no
sftp server:

- probes use shell builtins only (`for f in /proc/[0-9]*/comm; do ...`), never
  `ls`, `hostname`, `sha256sum` or `head`;
- files are pushed as `printf` octal chunks and the receiver's checksum is
  compared, so a corrupted push fails loudly instead of failing a test later;
- temporary state lives in `/opt/state`, never `/tmp` (the SSH session brings a
  fresh `/tmp` per connection);
- every request has a timeout, and a timeout is a `BLOCKED` transport result,
  not a test failure.

QTP is intentionally small so other transports (serial, QEMU console, a second
phone in the rack) implement the same interface: `device.py` exposes one
`run()`/`probe()` pair and the suites never know which transport answered.

## Device manager

`detect_profile()` reads the profile from the device itself: model, codename,
SoC, RAM, storage, build id, kernel and OS version, with the SMS/IMEI-style
identifiers deliberately never collected. Each run upserts the profile into the
`devices` table, which is the lab's device inventory: what the lab has seen, with
which build and kernel, and when.

Multi-device operation is a list of transports, not a rewrite: two devices run
two `Session` objects against separate transports and the database keys every
result by `run_id`, so results from different phones never mix.

## Suites and test IDs

| Category | Covers | Examples |
|---|---|---|
| BOOT | kernel boot, services, readiness, panic markers | `QEAF-BOOT-001..004` |
| CPU | topology, frequency scaling, scheduler, stability | `QEAF-CPU-001..004` |
| MEM | memory map, pressure, leak soak | `QEAF-MEM-001..003` |
| GPU | display, compositor, render path, GLES probe | `QEAF-GPU-001..003` |
| DSP | ADSP/CDSP presence, hardware reporting | `QEAF-DSP-001..003` |
| NET | interfaces, routing, link, transfer | `QEAF-NET-001..003` |
| AUD | card enumeration, routing, playback path | `QEAF-AUD-001..002` |
| CAM | sensor probe, frame capture | `QEAF-CAM-001..002` |
| SEN | IIO enumeration and live readings | `QEAF-SEN-001..002` |
| PWR | battery, charge state, wall-power behaviour | `QEAF-PWR-001..003` |
| THM | thermal limits and mitigation state | `QEAF-THM-001..002` |
| SEC | container signature enforcement | `QEAF-SEC-001..002` |
| STB | soak, zombies, service restart storms | `QEAF-STB-001..003` |
| OTA | package integrity and update path | `QEAF-OTA-001..002` |
| RCV | recovery interface and slot state | `QEAF-RCV-001..002` |
| IO | storage read/write, filesystem, sdcard | `QEAF-IO-001..003` |
| APP | shell, console and runtime availability | `QEAF-APP-001..002` |

The lab currently registers 44 cases across those categories; `qat.py list`
prints the current set with severity.

Five statuses, and only one of them is success:

- `PASS` — the expected behaviour was observed, with evidence;
- `FAIL` — the device misbehaved (a defect);
- `BLOCKED` — the lab could not run the test (transport, missing tool);
- `UNAVAILABLE` — the hardware or driver is absent on this build;
- `UNSUPPORTED` — the image has no probe for it (e.g. no GLES binary yet).

`UNAVAILABLE` and `UNSUPPORTED` never count as `PASS`. A blank value is reported
as exactly that instead of being filled with a plausible number.

## Telemetry and events

`telemetry.py` samples CPU load, frequencies, thermal zones, memory, battery,
display and GPU state; a soak run stores the series so a leak shows as a slope
instead of a single number. Every state change is also an event row with the
schema the spec asks for:

```
event_id, run_id, timestamp, device_id, build_id, test_id, component, kind,
severity, detail
```

`kind` is one of `run_started`, `test_finished`, `defect_opened`,
`gate_decision`. `qat.py events` prints the stream; `artifacts/<run>/events.jsonl`
is the same stream for a pipeline to ingest. Values a build cannot provide are
recorded as `null` with a reason, never invented.

## Endurance profiles

`qat.py endurance` is the long run: it samples the device (temperature, battery,
available memory, uptime, load, GPU clock) every `--interval` seconds for
`--minutes`, and it stops on its own instead of letting the device cross a limit:

- a measured thermal zone passes `--max-temp` (default 70 C);
- the battery falls under `--min-battery` (default 20%);
- uptime goes backwards, which means the device rebooted;
- available memory fell more than 5% over the profile (a leak worth a defect).

The zone classification matters here: the limit management hardware reports its
configured trip point as a "temperature", so `endurance.py` counts only real
measurement zones and reports the limit zones separately (`QEAF-THM-004` keeps
that distinction honest). The verdict, the stop reason and the full series land
in `artifacts/<run>/endurance.json`, and the run is stored with the events
`endurance_started` / `endurance_finished`.

## Defect register and release gate

`defects.py` turns every `FAIL`/`BLOCKED` row into a defect record with a
generated id (`QEAF-D<run>-NN`), a class (P0/P1/P2/P3 by category and known
issue), the evidence path, and where it blocks. Known defects carry a title, a
root-cause note and the intended fix.

The gate is deliberately simple and hard to game: **every P0 and P1 case must
pass with evidence**. `UNAVAILABLE`/`UNSUPPORTED` cases are listed in the
decision, never counted as passes. `qat.py run --gate` exits non-zero while a
blocker is open, and `DECISION NOT_READY` names each blocker.

## Safety limits baked into the suites

- no destructive memory tests over RAM the kernel or firmware is using;
- no unbounded flash writes; partition writes only when the test is explicitly
  selected and a verified backup exists;
- no deep battery discharge and no charge beyond the verified limit;
- tests stop when a thermal zone passes the verified safe limit, and thermal
  protection is never disabled to make a benchmark look better;
- no emergency calls, no SMS to unapproved numbers;
- no IMEI, serial or personal identifier in any report: identifiers are masked.

## Adding a test

```python
@register("QEAF-XXX-004", category="XXX", name="...", purpose="...",
          procedure=["..."], expected="...", fail_when="...", severity="P1")
def my_test(device: Device) -> Result:
    probe = device.probe("...shell builtins only...")
    evidence = {"probe": probe.stdout[-800:], "exit": probe.exit_code}
    if probe.exit_code != 0:
        return Result.failed("what went wrong", evidence=evidence)
    return Result.passed("what was observed", evidence=evidence)
```

Rules for suite authors: read the real device output before writing a parser
(most early failures in this lab were parser bugs, not device defects), keep the
evidence payload small but decisive, and prefer `UNAVAILABLE`/`UNSUPPORTED` over
guessing when the build has no driver or probe.
