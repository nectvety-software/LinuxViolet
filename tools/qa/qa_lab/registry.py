"""Test case registry.

A test case carries the metadata the QA plan requires (id, category, purpose,
procedure, expected and fail criteria, severity, requirements) and a callable
that returns a ``Result``. Nothing is marked PASS without evidence: the runner
refuses a PASS that carries no evidence dictionary.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Callable

PASS = "PASS"
FAIL = "FAIL"
BLOCKED = "BLOCKED"
NOT_RUN = "NOT_RUN"
UNAVAILABLE = "UNAVAILABLE"
UNSUPPORTED = "UNSUPPORTED"

CATEGORIES = {
    "BOOT": "boot validation",
    "CPU": "CPU validation",
    "MEM": "memory validation",
    "GPU": "GPU validation",
    "DSP": "graphics/display validation",
    "STR": "storage validation",
    "NET": "network validation",
    "AUD": "audio validation",
    "CAM": "camera validation",
    "SEN": "sensor validation",
    "PWR": "power validation",
    "THM": "thermal validation",
    "SEC": "security validation",
    "STB": "stability validation",
    "OTA": "update validation",
    "RCV": "recovery validation",
    "APP": "application compatibility",
}

SEVERITIES = ("P0", "P1", "P2", "P3")


@dataclass
class Result:
    status: str
    summary: str
    evidence: dict[str, Any] = field(default_factory=dict)
    measurements: dict[str, Any] = field(default_factory=dict)
    notes: list[str] = field(default_factory=list)
    artifacts: list[str] = field(default_factory=list)

    @classmethod
    def passed(cls, summary: str, **kwargs: Any) -> "Result":
        return cls(status=PASS, summary=summary, **kwargs)

    @classmethod
    def failed(cls, summary: str, **kwargs: Any) -> "Result":
        return cls(status=FAIL, summary=summary, **kwargs)

    @classmethod
    def blocked(cls, summary: str, **kwargs: Any) -> "Result":
        return cls(status=BLOCKED, summary=summary, **kwargs)

    @classmethod
    def unavailable(cls, summary: str, **kwargs: Any) -> "Result":
        return cls(status=UNAVAILABLE, summary=summary, **kwargs)

    @classmethod
    def unsupported(cls, summary: str, **kwargs: Any) -> "Result":
        return cls(status=UNSUPPORTED, summary=summary, **kwargs)


@dataclass
class TestCase:
    id: str
    category: str
    name: str
    purpose: str
    procedure: list[str]
    expected: str
    fail_when: str
    severity: str
    run: Callable[[Any], Result]
    requirements: list[str] = field(default_factory=list)
    timeout: float = 60.0
    retries: int = 0
    tags: list[str] = field(default_factory=list)

    def as_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "category": self.category,
            "name": self.name,
            "purpose": self.purpose,
            "procedure": self.procedure,
            "expected": self.expected,
            "fail_when": self.fail_when,
            "severity": self.severity,
            "requirements": self.requirements,
            "timeout": self.timeout,
            "tags": self.tags,
        }


REGISTRY: dict[str, TestCase] = {}


def register(case_id: str, *, category: str, name: str, purpose: str,
             procedure: list[str], expected: str, fail_when: str,
             severity: str = "P2", requirements: list[str] | None = None,
             timeout: float = 60.0, retries: int = 0,
             tags: list[str] | None = None) -> Callable:
    """Decorator that turns a function into a registered test case."""
    if category not in CATEGORIES:
        raise ValueError(f"{case_id}: unknown category {category}")
    if severity not in SEVERITIES:
        raise ValueError(f"{case_id}: unknown severity {severity}")

    def wrapper(func: Callable[[Any], Result]) -> Callable[[Any], Result]:
        if case_id in REGISTRY:
            raise ValueError(f"{case_id} is registered twice")
        REGISTRY[case_id] = TestCase(
            id=case_id,
            category=category,
            name=name,
            purpose=purpose,
            procedure=procedure,
            expected=expected,
            fail_when=fail_when,
            severity=severity,
            run=func,
            requirements=requirements or ["QEAF device reachable over the lab transport"],
            timeout=timeout,
            retries=retries,
            tags=tags or [],
        )
        return func

    return wrapper


def select(category: str | list[str] | None = None, ids: list[str] | None = None,
           tags: list[str] | None = None) -> list[TestCase]:
    cases = sorted(REGISTRY.values(), key=lambda case: case.id)
    if category:
        wanted = {item.upper() for item in
                  ([category] if isinstance(category, str) else category)}
        cases = [case for case in cases if case.category in wanted]
    if ids:
        wanted = {item.upper() for item in ids}
        cases = [case for case in cases if case.id.upper() in wanted
                 or any(case.id.upper().startswith(item) for item in wanted)]
    if tags:
        cases = [case for case in cases if set(tags) & set(case.tags)]
    return cases
