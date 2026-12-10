"""Build the arm64 hello package set used to verify qeaf-run on the phone.

Produces under tools/qeaf/test/:
    app/            extracted app directory (manifest + native/arm64/app.qen)
    hello.qeapp     the application package
    hello.vqea      the distribution container (payload + SIGNATURE)
    hello.vqea-run  self-extracting single file (qeaf-run + tar.gz payload)
"""

import json
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TEST = HERE / "test"
APP = TEST / "app"
TEMPLATE = Path("/mnt/d/desktop-webapps/VQEAFEngine/template_qeapp_native")

MANIFEST = {
    "format": "qeapp",
    "format_version": 2,
    "abi_version": 6,
    "runtime": "native",
    "id": "org.novalinux.hello",
    "name": "Hello QEAF",
    "version": "1.0.0",
    "description": "Native QEAF v6 Material Design app on NovaLinux",
    "publisher": "NovaLinux",
    "author": "QEAF SDK",
    "entry": "native/arm64/app.qen",
    "icon": "assets/icon.rgba",
    "font": "google-sans-flex",
    "min_os": "0.2.0",
    "architecture": ["arm64"],
    "permissions": ["ui.display", "input.receive"],
    "dependencies": [],
    "signature": None,
}

CONTAINER = {
    "format": "vqea",
    "format_version": 1,
    "id": "org.novalinux.hello",
    "name": "Hello QEAF",
    "version": "1.0.0",
    "entry": "payload/hello.qeapp",
    "package": {"path": "payload/hello.qeapp"},
    "fonts": [],
    "advanced": {"features": []},
}


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8")


def zip_tree(root, output, stored=()):
    with zipfile.ZipFile(output, "w", zipfile.ZIP_STORED) as zf:
        for path in sorted(Path(root).rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            info = zipfile.ZipInfo(rel, (1980, 1, 1, 0, 0, 0))
            info.compress_type = (zipfile.ZIP_STORED if rel in stored
                                  else zipfile.ZIP_DEFLATED)
            zf.writestr(info, path.read_bytes())


def main():
    subprocess.run([sys.executable, str(HERE / "make-qen.py"),
                    str(TEMPLATE / "src"), str(TEST / "app.qen")], check=True)

    if APP.exists():
        shutil.rmtree(APP)
    (APP / "native" / "arm64").mkdir(parents=True)
    (APP / "assets").mkdir(parents=True)
    write_json(APP / "manifest.json", MANIFEST)
    shutil.copy2(TEST / "app.qen", APP / "native" / "arm64" / "app.qen")
    shutil.copy2(TEMPLATE / "assets" / "icon.rgba", APP / "assets" / "icon.rgba")

    zip_tree(APP, TEST / "hello.qeapp")

    stage = TEST / "container"
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "payload").mkdir(parents=True)
    write_json(stage / "manifest.vqea.json", CONTAINER)
    shutil.copy2(TEST / "hello.qeapp", stage / "payload" / "hello.qeapp")
    (stage / "SIGNATURE").write_text("0" * 64 + "\n", encoding="ascii")
    zip_tree(stage, TEST / "hello.vqea")

    runtime = HERE / "qeaf-run"
    if not runtime.is_file():
        raise SystemExit("build qeaf-run first (bash build.sh)")
    subprocess.run([sys.executable, str(HERE / "qeaf-bundle.py"),
                    "--runtime", str(runtime), "--app", str(APP),
                    "-o", str(TEST / "hello.vqea-run")], check=True)
    for name in ("hello.qeapp", "hello.vqea", "hello.vqea-run"):
        p = TEST / name
        print("%-18s %7d bytes" % (name, p.stat().st_size))


if __name__ == "__main__":
    main()
