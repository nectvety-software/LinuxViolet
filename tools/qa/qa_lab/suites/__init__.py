"""All QA suites. Importing this module registers every test case."""
from . import boot, compute, graphics, io, media, power, stability, trust  # noqa: F401

__all__ = ["boot", "compute", "graphics", "io", "media", "power", "stability", "trust"]
