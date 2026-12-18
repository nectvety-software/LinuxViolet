"""Build an aarch64 .qen module from a QEAPP src/ directory.

Mirrors the SDK compiler flags (freestanding PIC, -mstrict-align on arm64) but
uses the aarch64-linux-gnu cross compiler available in WSL instead of zig, then
links with the SDK's qenlink/qen modules. Usage:

    python3 make-qen.py <src-dir> <out.qen> [--abi 6]
"""

import argparse
import importlib.util
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
INCLUDE = HERE / "include"
# The SDK compiler is a first-party tree of the engine repo. This used to point
# at a temporary probe directory (`tmp/font-sdk-probe`) that no longer exists.
ENGINE = Path("/mnt/d/desktop-webapps/VQEAFEngine/sdk/compiler")
CC_ARM64 = os.environ.get("CC_ARM64", "aarch64-linux-gnu-gcc-12")
CC_X86_64 = os.environ.get("CC_X86_64", "gcc")

CFLAGS = [
    "-fPIC", "-ffreestanding", "-fno-stack-protector", "-fno-jump-tables",
    "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def compile_module(src_dir, out_path, abi=6, arch="arm64"):
    src_dir = Path(src_dir).resolve()
    qen = load("qeaf_qen", ENGINE / "qen.py")
    qenlink = load("qeaf_qenlink", ENGINE / "qenlink.py")
    sources = sorted(src_dir.rglob("*.c"))
    if not sources:
        raise SystemExit("no C sources under %s" % src_dir)
    cc = CC_ARM64 if arch == "arm64" else CC_X86_64
    flags = CFLAGS + (["-mstrict-align"] if arch == "arm64" else [])
    with tempfile.TemporaryDirectory(prefix="qencc-") as tmp:
        objects = []
        for source in sources:
            obj = Path(tmp) / (source.stem + ".o")
            # The mirror must stay byte-identical to VQEAFEngine, so include it
            # as a system directory: GCC 12/15 warns on a couple of upstream
            # header constructs that the SDK's zig/clang build accepts.
            cmd = [cc] + flags + ["-isystem", str(INCLUDE), "-I", str(src_dir),
                                  "-c", str(source), "-o", str(obj)]
            proc = subprocess.run(cmd, capture_output=True, text=True)
            if proc.returncode != 0:
                sys.stderr.write(proc.stderr)
                raise SystemExit("compile failed: %s" % source)
            objects.append(obj)
        linked = qenlink.link_objects(objects, arch)
    if not linked["code"]:
        raise SystemExit("module has no code section")
    module = qen.build_module(linked["code"], linked["rodata"], linked["data"],
                              linked["bss_size"], linked["exports"], arch=arch,
                              min_api=abi, abi_version=abi,
                              entry_offset=linked["entry_offset"])
    errors = qen.validate_module(module, arch)
    if errors:
        raise SystemExit("\n".join(errors))
    Path(out_path).write_bytes(module)
    print("module: %s code=%d rodata=%d data=%d bss=%d exports=%d"
          % (out_path, len(linked["code"]), len(linked["rodata"]),
             len(linked["data"]), linked["bss_size"], len(linked["exports"])))
    return out_path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src_dir")
    ap.add_argument("out")
    ap.add_argument("--abi", type=int, default=6)
    ap.add_argument("--arch", choices=("arm64", "x86_64"), default="arm64")
    args = ap.parse_args()
    compile_module(args.src_dir, args.out, args.abi, args.arch)


if __name__ == "__main__":
    main()
